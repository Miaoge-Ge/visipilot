/**
 * @file  module.cpp
 * @brief `_visipilot`：SikuliX 风格脚本 API 的 pybind11 绑定。
 *
 * 本文件是 Step 13 的全部 C++ 侧实现：一个进程级 `Runtime`（平台后端 + 设置 +
 * `AutomationActor` + `Screen`）、脚本可见的类（`Screen`/`Region`/`Pattern`/`Match`/
 * `Color`/`Location`/`Offset`/`Settings`/`ImagePath`/`Key`）、模块级便捷函数，以及
 * 不依赖桌面的纯函数（`find_in_image` / `read_text_in_image`，供 CI 测试真实匹配与
 * 真实 OCR）。
 *
 * ## 装配顺序（与 CLI / docs/03-architecture.md §10 一致）
 *
 * 1. `create_platform()` 取平台三件套；
 * 2. 在把 `Platform` move 进 `AutomationActor` **之前**枚举 `monitors()`（actor 不暴露
 *    它独占的平台对象，见 `core/screen.h` 文件头）；
 * 3. `Screen` 必须比 `Region` 活得久，`AutomationActor` 必须比 `Screen` 活得久。
 *
 * `Runtime` 用 `shared_ptr` 同时持有 actor 与 screen：Python 侧对象（`Region`/`Match`）
 * 只保存快照，因此 `initialize()`/`shutdown()` 与正在执行的调用并发时不会悬垂——
 * 旧 actor 会活到最后一个快照释放，且其方法在 `shutdown()` 之后安全返回
 * `NotInitialized`（见 `core/automation.h` 的生命周期契约）。
 *
 * ## GIL
 *
 * 捕获、模板匹配、等待、OCR 都是阻塞调用：这些调用在进入前把需要的 Python 参数
 * 转成 C++ 值，再 `py::gil_scoped_release` 释放 GIL，返回后重新持有 GIL 再构造
 * Python 对象。**释放期间不持有任何 `py::object`**，也不抛 Python 异常。
 *
 * ## 错误映射
 *
 * `Result<T>` 里的 `Error` 转成两个 Python 异常（都继承 `RuntimeError`）：
 * - `visipilot.NotInitialized`：`ErrorCode::NotInitialized`（未 `initialize()`、actor 已停）；
 * - `visipilot.FindFailed`：其余全部错误，异常实例带 `code`（稳定英文标识符）与 `detail`。
 *
 * 与 docs/04-compatibility.md §4 的偏离（Step 13 报告中说明）：`Match`/`Region` 用包装
 * 类而不是继承；`type` 只在 Python 包（`visipilot/__init__.py`、`sikuli.py`）里作为
 * `type_text` 别名覆盖内建；`Location`/`Offset` 是只读值类型。
 */

#include <pybind11/pybind11.h>

#include <array>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/automation.h"
#include "core/errors.h"
#include "core/finder.h"
#include "core/geometry.h"
#include "core/image.h"
#include "core/image_path.h"
#include "core/match.h"
#include "core/ocr.h"
#include "core/pattern.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/region.h"
#include "core/screen.h"
#include "core/screen_image.h"
#include "core/settings.h"
#include "core/text_search.h"
#include "visipilot/core/version.h"
#include "platform/backend.h"
#include "platform/factory.h"

namespace visipilot::py
{

namespace
{

namespace py = pybind11;
namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// UTF-8 路径
// ---------------------------------------------------------------------------

/**
 * @brief UTF-8 字符串转 `std::filesystem::path`。
 *
 * Windows 上 `path(std::string)` 按 ANSI 代码页解释，中文路径会坏掉；统一走
 * `std::u8string`。与 core 内部的做法一致（见 `core/image_path.cpp`）。
 */
fs::path path_from_utf8(std::string_view text)
{
  const auto* begin = reinterpret_cast<const char8_t*>(text.data());
  return fs::path(std::u8string(begin, begin + text.size()));
}

/// @brief `std::filesystem::path` 转 UTF-8（用于错误信息与 `__repr__`）。
std::string utf8_from_path(const fs::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

// ---------------------------------------------------------------------------
// 错误类型与异常翻译
// ---------------------------------------------------------------------------

/**
 * @brief 所有 `Result` 错误在绑定层的统一异常载体。
 *
 * 只用一个 C++ 类型是为了让 pybind11 的翻译器只注册一次；Python 侧按 `code()` 选择
 * `NotInitialized` 还是 `FindFailed`。
 */
class VisiPilotError : public std::runtime_error
{
public:
  VisiPilotError(ErrorCode code, std::string detail)
      : std::runtime_error(std::string{to_string(code)} + ": " + detail), code_(code),
        detail_(std::move(detail))
  {
  }

  [[nodiscard]] ErrorCode code() const noexcept
  {
    return code_;
  }

  [[nodiscard]] const std::string& detail() const noexcept
  {
    return detail_;
  }

private:
  ErrorCode code_;
  std::string detail_;
};

/// 模块级异常类型（由 `create_exceptions()` 创建，模块属性持有一份引用）。
PyObject* g_find_failed = nullptr;
PyObject* g_not_initialized = nullptr;

[[noreturn]] void throw_error(const Error& error)
{
  throw VisiPilotError{error.code, error.detail};
}

/**
 * @brief 把 `Result<T>` 的错误变成 C++ 异常，成功时把值取出来。
 * @tparam T 成功值类型。
 * @param result 待检查的结果。
 * @return 成功值（移动）。
 */
template <class T> T take(Result<T>&& result)
{
  if (!result.has_value())
  {
    throw_error(result.error());
  }
  return std::move(result).value();
}

/// @brief `Result<void>` 版本：失败时抛出对应异常。
void require_ok(Result<void>&& result)
{
  if (!result.has_value())
  {
    throw_error(result.error());
  }
}

/**
 * @brief 把 C++ 字节串转成 `py::str`，非法 UTF-8 用 U+FFFD 替换。
 *
 * `Error::detail` 可能混入 Win32 的 ANSI 错误文本（中文 Windows 上是 GBK 字节），
 * 直接交给 `PyUnicode_FromString` 会抛 `UnicodeDecodeError`，把真正的错误码盖掉。
 * 绑定层只在展示错误时做有损替换；`ErrorCode` 本身始终是 ASCII。
 */
py::str safe_py_str(const std::string& text)
{
  PyObject* raw =
      PyUnicode_DecodeUTF8(text.data(), static_cast<Py_ssize_t>(text.size()), "replace");
  if (raw == nullptr)
  {
    PyErr_Clear();
    return py::str("");
  }
  return py::reinterpret_steal<py::str>(raw);
}

/**
 * @brief 构造带 `code`/`detail` 属性的 Python 异常实例并设置为当前错误。
 *
 * 不用 `py::exception<T>`：那只能带一条消息，脚本需要 `exc.code` 判断失败类别
 * （例如 `NotFound` 与 `Timeout` 走同一类 `FindFailed`）。
 */
void set_exception(PyObject* type, const VisiPilotError& error)
{
  py::str code{std::string{to_string(error.code())}};
  py::str detail = safe_py_str(error.detail());
  py::tuple args{2};
  args[0] = code;
  args[1] = detail;

  PyObject* raw = PyObject_Call(type, args.ptr(), nullptr);
  if (raw == nullptr)
  {
    // 异常类型本身被改坏（例如用户把 __init__ 换了）：退化为普通消息。
    PyErr_Clear();
    PyErr_SetObject(type, safe_py_str(error.what()).ptr());
    return;
  }
  py::object instance = py::reinterpret_steal<py::object>(raw);
  if (PyObject_SetAttrString(instance.ptr(), "code", code.ptr()) != 0)
  {
    PyErr_Clear();
  }
  if (PyObject_SetAttrString(instance.ptr(), "detail", detail.ptr()) != 0)
  {
    PyErr_Clear();
  }
  PyErr_SetObject(type, instance.ptr());
}

/**
 * @brief pybind11 异常翻译器：`VisiPilotError` → `FindFailed` / `NotInitialized`。
 * @param pointer 当前正在传播的 C++ 异常；可为空。
 */
void translate_visipilot_error(std::exception_ptr pointer)
{
  try
  {
    if (pointer)
    {
      std::rethrow_exception(pointer);
    }
  }
  catch (const VisiPilotError& error)
  {
    set_exception(error.code() == ErrorCode::NotInitialized ? g_not_initialized : g_find_failed,
                  error);
  }
  catch (...)
  {
    // 交给 pybind11 的默认翻译器：必须重新抛出。`apply_exception_translators` 把
    // "翻译器正常返回"当成已处理；若这里吞掉 `py::value_error`/`py::type_error`
    // 等标准异常，Python 侧只会看到 "returned NULL without setting an exception"。
    throw;
  }
}

/**
 * @brief 创建并注册两个 Python 异常类型。
 * @param module 扩展模块。
 */
void create_exceptions(py::module_& module)
{
  g_find_failed = PyErr_NewExceptionWithDoc(
      "visipilot.FindFailed",
      "An visipilot operation failed. Attributes: ``code`` (stable identifier such as\n"
      "``NotFound``/``Timeout``) and ``detail`` (technical message).",
      PyExc_RuntimeError, nullptr);
  if (g_find_failed == nullptr)
  {
    throw py::error_already_set();
  }
  module.attr("FindFailed") = py::reinterpret_borrow<py::object>(g_find_failed);

  g_not_initialized = PyErr_NewExceptionWithDoc(
      "visipilot.NotInitialized",
      "The visipilot runtime has not been initialized (call ``visipilot.initialize()`` first).",
      PyExc_RuntimeError, nullptr);
  if (g_not_initialized == nullptr)
  {
    throw py::error_already_set();
  }
  module.attr("NotInitialized") = py::reinterpret_borrow<py::object>(g_not_initialized);
}

// ---------------------------------------------------------------------------
// Runtime
// ---------------------------------------------------------------------------

/**
 * @brief `Screen` 与其宿主的快照。
 *
 * `Screen` 只持有 `AutomationActor&`，不拥有 actor；快照把 actor 的 `shared_ptr`
 * 一起带出来，保证 Python 侧对象（`Region`/`Match`）在 `shutdown()` 之后仍然
 * 可以安全地调用（actor 已停，返回 `NotInitialized` 而不是访问已释放内存）。
 */
struct ScreenRef
{
  std::shared_ptr<AutomationActor> actor;
  std::shared_ptr<Screen> screen;
};

/**
 * @brief 把 IDE 环境变量里的时序覆盖到设置；定义在 `runtime()` 之后。
 * @param settings 将被 Runtime 采用的设置。
 */
void apply_input_timing_environment(Settings& settings);

/**
 * @brief 进程级单例：平台后端、设置、actor 与主屏。
 *
 * 所有 Python 入口都通过 `runtime()` 访问它。GIL 保证同一时刻只有一个 Python 线程
 * 在改这些成员；阻塞调用期间虽然释放 GIL，但只读取快照，不碰 `Runtime` 的裸指针。
 */
class Runtime
{
public:
  /// @brief 是否已经成功 `initialize()` 且尚未 `shutdown()`。
  [[nodiscard]] bool initialized() const noexcept
  {
    return initialized_;
  }

  /**
   * @brief 装配平台后端。
   *
   * 重复调用先 `shutdown()`。设置文件读不出来时打印 warning 并继续用默认值；
   * 平台工厂失败（例如 `VISIPILOT_BACKEND` 拼错）直接抛异常。
   *
   * @param settings_path settings.json 路径；空串表示 `%APPDATA%\VisiPilot\settings.json`。
   */
  void initialize(const std::string& settings_path)
  {
    shutdown();

    const fs::path file =
        settings_path.empty() ? app_data_dir() / "settings.json" : path_from_utf8(settings_path);
    SettingsLoadResult loaded = load_settings(file);
    if (!loaded.ok)
    {
      warn("cannot load settings '" + utf8_from_path(file) + "': " + loaded.error +
           "; using defaults");
    }
    for (const std::string& message : loaded.warnings)
    {
      warn(message);
    }

    // IDE 偏好页保存的时序通过环境变量传进子进程；显式环境变量优先于 settings.json。
    apply_input_timing_environment(loaded.settings);

    Result<platform::Platform> created = platform::create_platform();
    if (!created.has_value())
    {
      throw_error(created.error());
    }

    // monitors() 必须在 Platform move 进 actor 之前取（actor 不暴露平台对象）。
    const std::vector<platform::MonitorInfo> monitors = created.value().screen->monitors();

    settings_ = std::move(loaded.settings);
    // 命令超时随可配置时序放大：否则 5 s 的按下保持会让一次合法点击先返回 Timeout。
    auto actor = std::make_shared<AutomationActor>(
        std::move(created).value(), command_timeout_for(input_timing_from(settings_)));

    monitors_ = monitors;
    actor_ = std::move(actor);
    screen_ = std::make_shared<Screen>(*actor_, settings_, monitors_, 0);
    initialized_ = true;
  }

  /**
   * @brief 停止自动化线程并释放屏幕对象；幂等。
   *
   * 仍在执行的调用持有快照里的 `shared_ptr`，会延后 actor 的析构（安全，见文件头）。
   */
  void shutdown()
  {
    screen_.reset();
    actor_.reset();
    initialized_ = false;
  }

  /**
   * @brief 取当前 screen/actor 快照。
   * @return 两者均非空的快照。
   * @throws VisiPilotError `NotInitialized`（未初始化或已停止）。
   */
  [[nodiscard]] ScreenRef require_screen() const
  {
    ScreenRef ref;
    ref.actor = actor_;
    ref.screen = screen_;
    if (!ref.actor || !ref.screen || !initialized_)
    {
      throw_error(Error{ErrorCode::NotInitialized,
                        "the visipilot runtime is not initialized; call visipilot.initialize() first"});
    }
    return ref;
  }

  /// @brief 当前设置（未初始化时为默认值，`Settings` 属性在 initialize 前也可读写）。
  [[nodiscard]] const Settings& settings() const noexcept
  {
    return settings_;
  }

  /// @brief 设置副本（属性 setter 用 copy-modify-apply）。
  [[nodiscard]] Settings settings_copy() const
  {
    return settings_;
  }

  /**
   * @brief 替换设置并重建 `Screen`（`Screen` 在构造时复制设置与 ImagePath）。
   * @param next 新设置。
   */
  void set_settings(Settings next)
  {
    settings_ = std::move(next);
    if (initialized_ && actor_)
    {
      screen_ = std::make_shared<Screen>(*actor_, settings_, monitors_, 0);
    }
  }

  /// @brief 追加一个图片搜索目录（等价于 `ImagePath.add()`）。
  void add_image_path(const std::string& directory)
  {
    Settings next = settings_;
    next.image_path.push_back(directory);
    set_settings(std::move(next));
  }

  /// @brief 删除一个图片搜索目录。
  void remove_image_path(const std::string& directory)
  {
    Settings next = settings_;
    for (auto it = next.image_path.begin(); it != next.image_path.end();)
    {
      if (*it == directory)
      {
        it = next.image_path.erase(it);
      }
      else
      {
        ++it;
      }
    }
    set_settings(std::move(next));
  }

  /// @brief 清空图片搜索目录。
  void clear_image_path()
  {
    Settings next = settings_;
    next.image_path.clear();
    set_settings(std::move(next));
  }

  /// @brief 打印一条 warning 到 `sys.stderr`（调用方必须持有 GIL）。
  static void warn(const std::string& message)
  {
    PySys_WriteStderr("visipilot: warning: %s\n", message.c_str());
  }

private:
  Settings settings_{};
  std::vector<platform::MonitorInfo> monitors_;
  std::shared_ptr<AutomationActor> actor_;
  std::shared_ptr<Screen> screen_;
  bool initialized_ = false;
};

/**
 * @brief 取进程级 Runtime。
 *
 * 故意不析构（`new` 出来不 delete）：Python 解释器退出时重新进入 C++ 静态析构阶段
 * 会与 pybind11 的模块清理纠缠；真正的清理由 `Py_AtExit` 调 `shutdown()` 完成。
 */
Runtime& runtime()
{
  static Runtime* instance = new Runtime();
  return *instance;
}

/**
 * @brief 把 IDE 通过环境变量传入的时序覆盖到设置（QSettings → 子进程的桥）。
 *
 * IDE 的偏好设置存在 QSettings 里，脚本运行在独立的 Python 子进程；两者之间没有
 * 共享的 C++ 对象。偏好页保存时把八个值导出成 `VISIPILOT_*_MS` 环境变量，子进程
 * 继承后在这里覆盖 settings.json 的对应字段，从而实现"改完偏好，下一次运行即生效"。
 * 非法值（非整数、越界）忽略并打 warning，不阻断脚本。
 *
 * @param settings 读盘/默认值得到、将被 Runtime 采用的设置。
 */
void apply_input_timing_environment(Settings& settings)
{
  struct Entry
  {
    const char* name;
    int Settings::* member;
  };

  constexpr std::array<Entry, 8> entries{{
      {"VISIPILOT_MOUSE_MOVE_DELAY_MS", &Settings::mouse_move_delay_ms},
      {"VISIPILOT_MOUSE_CLICK_HOLD_MS", &Settings::mouse_click_hold_ms},
      {"VISIPILOT_MOUSE_DOUBLE_CLICK_INTERVAL_MS", &Settings::mouse_double_click_interval_ms},
      {"VISIPILOT_MOUSE_POST_CLICK_DELAY_MS", &Settings::mouse_post_click_delay_ms},
      {"VISIPILOT_KEY_PRESS_DURATION_MS", &Settings::key_press_duration_ms},
      {"VISIPILOT_KEY_INTERVAL_MS", &Settings::key_interval_ms},
      {"VISIPILOT_TEXT_TYPING_INTERVAL_MS", &Settings::text_typing_interval_ms},
      {"VISIPILOT_SCROLL_DELAY_MS", &Settings::scroll_delay_ms},
  }};

  for (const Entry& entry : entries)
  {
    const char* raw = std::getenv(entry.name);
    if (raw == nullptr || *raw == '\0')
    {
      continue;
    }

    char* end = nullptr;
    errno = 0;
    const long parsed = std::strtol(raw, &end, 10);
    if (end == raw || *end != '\0' || errno != 0 || parsed < kMinInputTimingMs ||
        parsed > kMaxInputTimingMs)
    {
      Runtime::warn(std::string{"ignoring invalid "} + entry.name + "='" + raw +
                    "' (expected 0-5000)");
      continue;
    }
    settings.*(entry.member) = static_cast<int>(parsed);
  }
}

// ---------------------------------------------------------------------------
// 值类型
// ---------------------------------------------------------------------------

/// @brief `Location`：上游脚本里的坐标点（只读值类型）。
struct PyLocation
{
  int x = 0;
  int y = 0;
};

/// @brief `Offset`：上游脚本里的位移量（只读值类型）。
struct PyOffset
{
  int dx = 0;
  int dy = 0;
};

/// @brief `Color`：BGR 拆分后的 RGB 值（0-255）。
struct PyColor
{
  int r = 0;
  int g = 0;
  int b = 0;

  /// @brief 0xRRGGBB 形式的整数（与上游 `Color.getRGB()` 对齐）。
  [[nodiscard]] int getRGB() const noexcept
  {
    return (r << 16) | (g << 8) | b;
  }
};

/// @brief 模板：内部 `visipilot::Pattern` 加上原始路径（只用于 `__repr__`）。
struct PyPattern
{
  visipilot::Pattern pattern;
  std::string source;

  PyPattern(const std::string& path, double similarity)
  {
    Result<Image> image = Image::from_file(path_from_utf8(path));
    if (!image.has_value())
    {
      throw_error(image.error());
    }
    pattern.image = std::move(image).value();
    pattern.similarity = similarity;
    source = path;
  }
};

/**
 * @brief 一个操作目标：屏幕 + 矩形 + 脚本目录。
 *
 * 所有 `Screen`/`Region` 方法都折算成对它的操作，避免两套实现。
 */
struct RegionTarget
{
  ScreenRef ref;
  Rect rect{};
  fs::path base_dir;
};

/// @brief 一次命中：核心 `Match` + 宿主快照 + 模板的目标偏移。
struct PyMatch
{
  visipilot::Match match;
  ScreenRef ref;
  Offset offset{};
  bool has_offset = false;

  /// @brief 点击/输入的目标点：显式 target_offset 优先，否则命中矩形中心。
  [[nodiscard]] Point target_point() const noexcept
  {
    if (!has_offset)
    {
      return match.rect.center();
    }
    return Point{match.rect.x + offset.dx, match.rect.y + offset.dy};
  }
};

/// @brief `Region` 绑定：保存一个 `RegionTarget`（可拷贝、可跨调用保存）。
struct PyRegion
{
  RegionTarget region;

  [[nodiscard]] RegionTarget target() const
  {
    return region;
  }
};

/// @brief `Screen` 绑定：无状态，每次操作取当前主屏。
struct PyScreen
{
  [[nodiscard]] RegionTarget target() const
  {
    ScreenRef ref = runtime().require_screen();
    return RegionTarget{ref, ref.screen->getBounds(), fs::path{}};
  }
};

// ---------------------------------------------------------------------------
// 模板/命中辅助
// ---------------------------------------------------------------------------

/// @brief 构造绑定层命中对象；`pattern` 非空时带上它的 target_offset。
PyMatch make_py_match(const Match& match, const ScreenRef& ref, const Pattern* pattern = nullptr)
{
  PyMatch result;
  result.match = match;
  result.ref = ref;
  if (pattern != nullptr && (pattern->target_offset.dx != 0 || pattern->target_offset.dy != 0))
  {
    result.offset = pattern->target_offset;
    result.has_offset = true;
  }
  return result;
}

/**
 * @brief 把可选的算法名写进模板；空串表示保持模板自带的算法。
 *
 * 模块级 `find(..., algorithm=...)` 与 `find_in_image(..., algorithm=...)` 共用这一处
 * 解析：非法值返回 `InvalidArgument`（不是回退到 automatic）。
 *
 * @param pattern  已解析的模板。
 * @param algorithm 算法名（空表示不覆盖）。
 * @return 设置好算法的模板或错误。
 */
Result<Pattern> apply_algorithm(Pattern pattern, const std::string& algorithm)
{
  if (algorithm.empty())
  {
    return pattern;
  }
  const std::optional<MatchAlgorithm> parsed = from_string(algorithm);
  if (!parsed.has_value())
  {
    return Error{ErrorCode::InvalidArgument,
                 "invalid algorithm '" + algorithm + "' (expected auto, sqdiff, ccorr or ccoeff)"};
  }
  pattern.algorithm = *parsed;
  return pattern;
}

/**
 * @brief 把 Python 参数（`Pattern` 或文件名）解析成 C++ `Pattern`。
 *
 * 文件名的解析顺序完全复用 `core::resolve_image`：脚本目录 → `Settings::ImagePath`
 * → 当前工作目录（见 `core/project.h`）。
 *
 * @param value     `Pattern` 实例或图片文件名（`str`）。
 * @param target    宿主（提供 `ImagePath` 与默认阈值）。
 * @param algorithm 可选的算法名（模块级函数的 `algorithm=` 关键字）；空表示不改。
 * @return 模板或解析/解码错误。
 */
Result<Pattern> resolve_pattern(py::handle value, const RegionTarget& target,
                                const std::string& algorithm = {})
{
  if (py::isinstance<PyPattern>(value))
  {
    return apply_algorithm(value.cast<PyPattern*>()->pattern, algorithm);
  }
  if (py::isinstance<py::str>(value))
  {
    const std::string name = py::cast<std::string>(value);
    VISIPILOT_TRY(auto image, resolve_image(target.base_dir, name, target.ref.screen->image_path()));
    return apply_algorithm(Pattern{std::move(image), target.ref.screen->settings().min_similarity},
                           algorithm);
  }
  throw py::type_error("expected a Pattern or an image file name");
}

/// @brief 命中结果转脚本可见的 dict（坐标是逻辑像素）。
py::dict match_dict(const Match& match)
{
  py::dict value;
  value["x"] = match.rect.x;
  value["y"] = match.rect.y;
  value["w"] = match.rect.w;
  value["h"] = match.rect.h;
  value["score"] = match.score;
  return value;
}

/// @brief 文本行转 dict（坐标是逻辑像素）。
py::dict text_line_dict(const TextLine& line)
{
  py::dict value;
  value["x"] = line.rect.x;
  value["y"] = line.rect.y;
  value["w"] = line.rect.w;
  value["h"] = line.rect.h;
  value["text"] = line.text;
  value["confidence"] = line.confidence;
  return value;
}

/// @brief 矩形转 dict。
py::dict rect_dict(const Rect& rect)
{
  py::dict value;
  value["x"] = rect.x;
  value["y"] = rect.y;
  value["w"] = rect.w;
  value["h"] = rect.h;
  return value;
}

/// @brief 捕获帧里的物理像素矩形换算成逻辑屏幕坐标（与 `core/region.cpp` 一致）。
Rect to_logical_rect(Rect pixels, const ScreenImage& shot)
{
  const double scale =
      static_cast<double>(shot.logical_dpi) / static_cast<double>(shot.image.dpi());
  const auto scaled = [scale](int value) { return static_cast<int>(std::lround(value * scale)); };
  return Rect{shot.logical_rect.x + scaled(pixels.x), shot.logical_rect.y + scaled(pixels.y),
              scaled(pixels.w), scaled(pixels.h)};
}

// ---------------------------------------------------------------------------
// 动作
// ---------------------------------------------------------------------------

/// @brief `click`/`doubleClick`/`rightClick`/`hover` 的统一种类。
enum class Action
{
  click,
  double_click,
  right_click,
  hover,
};

/// @brief 对命中矩形执行一个鼠标动作。
Result<void> apply_match_action(visipilot::Region& region, const Match& match, Action action)
{
  switch (action)
  {
  case Action::click:
    return region.click(match);
  case Action::double_click:
    return region.doubleClick(match);
  case Action::right_click:
    return region.rightClick(match);
  case Action::hover:
    return region.hover(match);
  }
  return Error{ErrorCode::InvalidArgument, "unknown action"};
}

/// @brief 先查找再对命中执行鼠标动作（`Screen.click("x.png")` 的语义）。
Result<void> apply_pattern_action(visipilot::Region& region, const Pattern& pattern, Action action)
{
  VISIPILOT_TRY(auto match, region.find(pattern));
  return apply_match_action(region, match, action);
}

// ---------------------------------------------------------------------------
// 操作实现（全部不碰 Python API，可在释放 GIL 时执行）
// ---------------------------------------------------------------------------

/// @brief 捕获目标区域；`path` 非空时保存 PNG。
Result<ScreenImage> capture_impl(const RegionTarget& target, const std::string& path)
{
  VISIPILOT_TRY(auto shot, target.ref.screen->capture(target.rect));
  if (!path.empty())
  {
    const Result<void> saved = shot.image.to_png(path_from_utf8(path));
    if (!saved.has_value())
    {
      return saved.error();
    }
  }
  return shot;
}

/// @brief 查找最佳命中。
Result<Match> find_impl(const RegionTarget& target, const Pattern& pattern)
{
  visipilot::Region region{*target.ref.screen, target.rect, target.base_dir};
  return region.find(pattern);
}

/// @brief 查找全部命中。
Result<std::vector<Match>> find_all_impl(const RegionTarget& target, const Pattern& pattern)
{
  visipilot::Region region{*target.ref.screen, target.rect, target.base_dir};
  return region.findAll(pattern);
}

/// @brief 带超时等待命中；`timeout <= 0` 用 `Settings::AutoWaitTimeout`。
Result<Match> wait_impl(const RegionTarget& target, const Pattern& pattern, double timeout)
{
  visipilot::Region region{*target.ref.screen, target.rect, target.base_dir};
  if (timeout > 0.0)
  {
    return region.wait(pattern, timeout);
  }
  return region.wait(pattern);
}

/// @brief 等待目标消失；`timeout <= 0` 用 `Settings::AutoWaitTimeout`。
Result<void> wait_vanish_impl(const RegionTarget& target, const Pattern& pattern, double timeout)
{
  visipilot::Region region{*target.ref.screen, target.rect, target.base_dir};
  if (timeout > 0.0)
  {
    return region.waitVanish(pattern, timeout);
  }
  return region.waitVanish(pattern);
}

/// @brief `Region.type`：先单击区域中心再输入。
Result<void> type_impl(const RegionTarget& target, const std::string& text)
{
  visipilot::Region region{*target.ref.screen, target.rect, target.base_dir};
  return region.type(text);
}

/// @brief `Region.paste`（v1 无剪贴板，等价于 type）。
Result<void> paste_impl(const RegionTarget& target, const std::string& text)
{
  visipilot::Region region{*target.ref.screen, target.rect, target.base_dir};
  return region.paste(text);
}

/// @brief 读取目标中心像素。
Result<Color> color_impl(const RegionTarget& target)
{
  visipilot::Region region{*target.ref.screen, target.rect, target.base_dir};
  return region.getColor();
}

/// @brief 解析 tessdata 目录：设置 → `VISIPILOT_TESSDATA` → 构建期默认值（空路径）。
fs::path ocr_data_dir()
{
  const Settings& settings = runtime().settings();
  if (!settings.ocr_data_path.empty())
  {
    return path_from_utf8(settings.ocr_data_path);
  }
  if (const char* from_env = std::getenv("VISIPILOT_TESSDATA");
      from_env != nullptr && *from_env != '\0')
  {
    return path_from_utf8(from_env);
  }
  return {};
}

/// @brief 在截图上做行级 OCR，并把坐标换算成逻辑屏幕坐标。
Result<std::vector<TextLine>> ocr_region_impl(const RegionTarget& target, const std::string& lang)
{
  VISIPILOT_TRY(auto shot, target.ref.screen->capture(target.rect));
  OcrEngine engine;
  const Result<void> initialized = engine.initialize(ocr_data_dir(), lang);
  if (!initialized.has_value())
  {
    return initialized.error();
  }
  VISIPILOT_TRY(auto lines, engine.lines(shot.image));
  for (TextLine& line : lines)
  {
    line.rect = to_logical_rect(line.rect, shot);
  }
  return lines;
}

/// @brief OCR 结果拼成多行文本（脚本里 `readText()` 的返回值）。
Result<std::string> read_text_impl(const RegionTarget& target, const std::string& lang)
{
  VISIPILOT_TRY(auto lines, ocr_region_impl(target, lang));
  std::string text;
  for (const TextLine& line : lines)
  {
    if (!text.empty())
    {
      text.push_back('\n');
    }
    text += line.text;
  }
  return text;
}

/// @brief 在目标区域里找第一行包含 `needle` 的文本。
Result<TextLine> find_text_impl(const RegionTarget& target, const std::string& needle,
                                const std::string& lang)
{
  VISIPILOT_TRY(auto lines, ocr_region_impl(target, lang));
  VISIPILOT_TRY(auto found, visipilot::find_text(lines, needle));
  if (!found.has_value())
  {
    return Error{ErrorCode::NotFound, "text not found: '" + needle + "'"};
  }
  return *found;
}

/// @brief 纯函数：在两张磁盘图片之间做模板匹配。
Result<Match> find_in_image_impl(const std::string& source_path, const std::string& target_path,
                                 double similarity, const std::string& algorithm)
{
  VISIPILOT_TRY(auto source, Image::from_file(path_from_utf8(source_path)));
  VISIPILOT_TRY(auto target_image, Image::from_file(path_from_utf8(target_path)));
  Pattern pattern{std::move(target_image)};
  pattern.similarity = similarity;
  VISIPILOT_TRY(Pattern configured, apply_algorithm(std::move(pattern), algorithm));
  Finder finder{source};
  VISIPILOT_TRY(auto matches, finder.find(configured));
  if (matches.empty())
  {
    return Error{ErrorCode::NotFound,
                 "no match for '" + target_path + "' in '" + source_path + "'"};
  }
  return matches.front();
}

/// @brief 纯函数：对磁盘图片做行级 OCR。
Result<std::vector<TextLine>> read_text_in_image_impl(const std::string& path,
                                                      const std::string& lang)
{
  VISIPILOT_TRY(auto image, Image::from_file(path_from_utf8(path)));
  OcrEngine engine;
  const Result<void> initialized = engine.initialize(ocr_data_dir(), lang);
  if (!initialized.has_value())
  {
    return initialized.error();
  }
  return engine.lines(image);
}

// ---------------------------------------------------------------------------
// Python 侧操作
// ---------------------------------------------------------------------------

/// @brief 捕获并可选保存 PNG；返回逻辑矩形 + 路径。
py::dict capture_target(const RegionTarget& target, const std::string& path)
{
  Result<ScreenImage> shot = [&]() -> Result<ScreenImage>
  {
    py::gil_scoped_release release;
    return capture_impl(target, path);
  }();
  if (!shot.has_value())
  {
    throw_error(shot.error());
  }
  py::dict value = rect_dict(shot.value().logical_rect);
  value["path"] = path;
  return value;
}

/// @brief 查找并返回 `Match`。
py::object find_target(const RegionTarget& target, py::handle value,
                       const std::string& algorithm = {})
{
  Result<Pattern> pattern = resolve_pattern(value, target, algorithm);
  if (!pattern.has_value())
  {
    throw_error(pattern.error());
  }
  const Pattern resolved = pattern.value();
  Result<Match> match = [&]() -> Result<Match>
  {
    py::gil_scoped_release release;
    return find_impl(target, resolved);
  }();
  if (!match.has_value())
  {
    throw_error(match.error());
  }
  return py::cast(make_py_match(match.value(), target.ref, &resolved));
}

/// @brief 查找全部命中。
py::list find_all_target(const RegionTarget& target, py::handle value,
                         const std::string& algorithm = {})
{
  Result<Pattern> pattern = resolve_pattern(value, target, algorithm);
  if (!pattern.has_value())
  {
    throw_error(pattern.error());
  }
  const Pattern resolved = pattern.value();
  Result<std::vector<Match>> matches = [&]() -> Result<std::vector<Match>>
  {
    py::gil_scoped_release release;
    return find_all_impl(target, resolved);
  }();
  if (!matches.has_value())
  {
    throw_error(matches.error());
  }
  py::list result;
  for (const Match& match : matches.value())
  {
    result.append(py::cast(make_py_match(match, target.ref, &resolved)));
  }
  return result;
}

/// @brief 目标是否存在（`timeout > 0` 时反复扫描，超时返回 false）。
bool exists_target(const RegionTarget& target, py::handle value, double timeout,
                   const std::string& algorithm = {})
{
  Result<Pattern> pattern = resolve_pattern(value, target, algorithm);
  if (!pattern.has_value())
  {
    // 与 core 的 `Region::exists` 一致：exists 从不失败，解析不到图片也返回 false。
    return false;
  }
  const Pattern resolved = pattern.value();
  return [&]() -> bool
  {
    py::gil_scoped_release release;
    visipilot::Region region{*target.ref.screen, target.rect, target.base_dir};
    if (timeout > 0.0)
    {
      return region.wait(resolved, timeout).has_value();
    }
    return region.exists(resolved).has_value();
  }();
}

/// @brief 等待命中。
py::object wait_target(const RegionTarget& target, py::handle value, double timeout,
                       const std::string& algorithm = {})
{
  Result<Pattern> pattern = resolve_pattern(value, target, algorithm);
  if (!pattern.has_value())
  {
    throw_error(pattern.error());
  }
  const Pattern resolved = pattern.value();
  Result<Match> match = [&]() -> Result<Match>
  {
    py::gil_scoped_release release;
    return wait_impl(target, resolved, timeout);
  }();
  if (!match.has_value())
  {
    throw_error(match.error());
  }
  return py::cast(make_py_match(match.value(), target.ref, &resolved));
}

/// @brief 等待目标消失。
void wait_vanish_target(const RegionTarget& target, py::handle value, double timeout,
                        const std::string& algorithm = {})
{
  Result<Pattern> pattern = resolve_pattern(value, target, algorithm);
  if (!pattern.has_value())
  {
    throw_error(pattern.error());
  }
  const Pattern resolved = pattern.value();
  require_ok(
      [&]() -> Result<void>
      {
        py::gil_scoped_release release;
        return wait_vanish_impl(target, resolved, timeout);
      }());
}

/// @brief 对模板或命中执行鼠标动作。
void action_target(const RegionTarget& target, py::handle value, Action action,
                   const std::string& algorithm = {})
{
  // `py::isinstance`/`resolve_pattern` 都碰 Python 对象，必须在释放 GIL 之前完成。
  std::optional<PyMatch> match;
  std::optional<Pattern> pattern;
  if (py::isinstance<PyMatch>(value))
  {
    // Match 已经命中，没有"再查找"这一步；algorithm 只对 Pattern/文件名有意义。
    match = *value.cast<PyMatch*>();
  }
  else
  {
    Result<Pattern> resolved = resolve_pattern(value, target, algorithm);
    if (!resolved.has_value())
    {
      throw_error(resolved.error());
    }
    pattern = resolved.value();
  }

  require_ok(
      [&]() -> Result<void>
      {
        py::gil_scoped_release release;
        visipilot::Region region{*target.ref.screen, target.rect, target.base_dir};
        if (match.has_value())
        {
          return apply_match_action(region, match->match, action);
        }
        return apply_pattern_action(region, *pattern, action);
      }());
}

/// @brief 输入文本（先单击区域中心）。
void type_target(const RegionTarget& target, const std::string& text)
{
  require_ok(
      [&]() -> Result<void>
      {
        py::gil_scoped_release release;
        return type_impl(target, text);
      }());
}

/// @brief 粘贴（v1 等价于输入）。
void paste_target(const RegionTarget& target, const std::string& text)
{
  require_ok(
      [&]() -> Result<void>
      {
        py::gil_scoped_release release;
        return paste_impl(target, text);
      }());
}

/// @brief 读取目标中心像素。
PyColor color_target(const RegionTarget& target)
{
  Result<Color> color = [&]() -> Result<Color>
  {
    py::gil_scoped_release release;
    return color_impl(target);
  }();
  if (!color.has_value())
  {
    throw_error(color.error());
  }
  return PyColor{color.value().r, color.value().g, color.value().b};
}

/**
 * @brief 把 `read_text`/`find_text` 的 `region` 参数转成操作目标。
 * @param value `None`（整屏）或 `Region` 实例。
 * @return 操作目标。
 */
RegionTarget target_from_region(py::handle value)
{
  if (value.is_none())
  {
    ScreenRef ref = runtime().require_screen();
    return RegionTarget{ref, ref.screen->getBounds(), fs::path{}};
  }
  if (py::isinstance<PyRegion>(value))
  {
    return value.cast<PyRegion*>()->target();
  }
  throw py::type_error("region must be None or a Region");
}

/// @brief 输入文本到当前焦点（不点击）。
void type_global(const std::string& text)
{
  ScreenRef ref = runtime().require_screen();
  require_ok(
      [&]() -> Result<void>
      {
        py::gil_scoped_release release;
        return ref.actor->type_text(text);
      }());
}

// ---------------------------------------------------------------------------
// 绑定
// ---------------------------------------------------------------------------

/// @brief 绑定 `Location` / `Offset` / `Color` 三个只读值类型。
void bind_value_types(py::module_& module)
{
  py::class_<PyLocation>(module, "Location", "A point in logical screen pixels.")
      .def(py::init<int, int>(), py::arg("x"), py::arg("y"))
      .def_readonly("x", &PyLocation::x)
      .def_readonly("y", &PyLocation::y)
      .def("__repr__", [](const PyLocation& self)
           { return "Location(" + std::to_string(self.x) + ", " + std::to_string(self.y) + ")"; });

  py::class_<PyOffset>(module, "Offset", "A two-dimensional integer offset.")
      .def(py::init<int, int>(), py::arg("dx"), py::arg("dy"))
      .def_readonly("dx", &PyOffset::dx)
      .def_readonly("dy", &PyOffset::dy)
      .def("__repr__", [](const PyOffset& self)
           { return "Offset(" + std::to_string(self.dx) + ", " + std::to_string(self.dy) + ")"; });

  py::class_<PyColor>(module, "Color", "An RGB colour read from a screen pixel.")
      .def(py::init<int, int, int>(), py::arg("r"), py::arg("g"), py::arg("b"))
      .def_readonly("r", &PyColor::r)
      .def_readonly("g", &PyColor::g)
      .def_readonly("b", &PyColor::b)
      .def("getRGB", &PyColor::getRGB, "Return the colour as 0xRRGGBB.")
      .def("__repr__",
           [](const PyColor& self)
           {
             return "Color(" + std::to_string(self.r) + ", " + std::to_string(self.g) + ", " +
                    std::to_string(self.b) + ")";
           });
}

/// @brief 绑定 `Pattern`。
void bind_pattern(py::module_& module)
{
  py::class_<PyPattern>(module, "Pattern",
                        "A template image plus the similarity threshold used to find it.")
      .def(py::init<const std::string&, double>(), py::arg("path"),
           py::arg("similar") = kDefaultSimilarity)
      .def(
          "similar",
          [](PyPattern& self, double similarity) -> PyPattern&
          {
            self.pattern.similarity = similarity;
            return self;
          },
          py::arg("similarity"), py::return_value_policy::reference_internal,
          "Set the acceptance threshold (0-1) and return self.")
      .def(
          "exact",
          [](PyPattern& self) -> PyPattern&
          {
            self.pattern.exact = true;
            return self;
          },
          py::return_value_policy::reference_internal, "Force exact matching and return self.")
      .def(
          "algorithm",
          [](PyPattern& self, const std::string& name) -> PyPattern&
          {
            const std::optional<MatchAlgorithm> parsed = from_string(name);
            if (!parsed.has_value())
            {
              throw py::value_error("invalid algorithm '" + name +
                                    "' (expected auto, sqdiff, ccorr or ccoeff)");
            }
            self.pattern.algorithm = *parsed;
            return self;
          },
          py::arg("algorithm"), py::return_value_policy::reference_internal,
          "Set the matching algorithm (auto, sqdiff, ccorr, ccoeff) and return self.")
      .def_property_readonly(
          "algorithm_name",
          [](const PyPattern& self) { return std::string{to_string(self.pattern.algorithm)}; },
          "The current matching algorithm as its stable short name.")
      .def(
          "target_offset",
          [](PyPattern& self, int dx, int dy) -> PyPattern&
          {
            self.pattern.target_offset = Offset{dx, dy};
            return self;
          },
          py::arg("dx"), py::arg("dy"), py::return_value_policy::reference_internal,
          "Click/type offset relative to the match rectangle's top-left corner.")
      .def_property_readonly("path", [](const PyPattern& self) { return self.source; })
      .def_property_readonly("similarity",
                             [](const PyPattern& self) { return self.pattern.similarity; })
      .def("__repr__",
           [](const PyPattern& self)
           {
             return "Pattern('" + self.source +
                    "', similar=" + std::to_string(self.pattern.similarity) + ")";
           });
}

/// @brief 绑定 `Match`。
void bind_match(py::module_& module)
{
  py::class_<PyMatch>(module, "Match", "A successful template match.")
      .def_property_readonly("x", [](const PyMatch& self) { return self.match.rect.x; })
      .def_property_readonly("y", [](const PyMatch& self) { return self.match.rect.y; })
      .def_property_readonly("w", [](const PyMatch& self) { return self.match.rect.w; })
      .def_property_readonly("h", [](const PyMatch& self) { return self.match.rect.h; })
      .def_property_readonly("score", [](const PyMatch& self) { return self.match.score; })
      .def(
          "target",
          [](const PyMatch& self)
          {
            const Point point = self.target_point();
            return PyLocation{point.x, point.y};
          },
          "The point used by click()/type(): target_offset if set, else the centre.")
      .def(
          "click",
          [](PyMatch& self)
          {
            const Point point = self.target_point();
            require_ok(
                [&]() -> Result<void>
                {
                  py::gil_scoped_release release;
                  return self.ref.actor->click(point, platform::MouseButton::left, 1);
                }());
          },
          "Click the match target point.")
      .def(
          "type",
          [](PyMatch& self, const std::string& text)
          {
            const Point point = self.target_point();
            require_ok(
                [&]() -> Result<void>
                {
                  py::gil_scoped_release release;
                  const Result<void> clicked =
                      self.ref.actor->click(point, platform::MouseButton::left, 1);
                  if (!clicked.has_value())
                  {
                    return clicked;
                  }
                  return self.ref.actor->type_text(text);
                }());
          },
          py::arg("text"), "Click the target point, then type UTF-8 text.")
      .def("__repr__",
           [](const PyMatch& self)
           {
             return "Match(" + std::to_string(self.match.rect.x) + ", " +
                    std::to_string(self.match.rect.y) + ", " + std::to_string(self.match.rect.w) +
                    ", " + std::to_string(self.match.rect.h) +
                    ", score=" + std::to_string(self.match.score) + ")";
           });
}

/// @brief 绑定 `Region` 与 `Screen` 共享的方法集。
template <class T> void bind_region_api(py::class_<T>& cls, const char* label)
{
  cls.def(
         "capture",
         [](const T& self, const std::string& path) { return capture_target(self.target(), path); },
         py::arg("path") = "", "Capture the region; save it as PNG when path is not empty.")
      .def(
          "find", [](const T& self, py::object image) { return find_target(self.target(), image); },
          py::arg("image"), "Find the best match for a Pattern or image file name.")
      .def(
          "find_all",
          [](const T& self, py::object image) { return find_all_target(self.target(), image); },
          py::arg("image"), "Find every match for a Pattern or image file name.")
      .def(
          "exists", [](const T& self, py::object image, double timeout)
          { return exists_target(self.target(), image, timeout); }, py::arg("image"),
          py::arg("timeout") = 0.0,
          "Return True when the image is on screen (wait up to timeout seconds).")
      .def(
          "wait", [](const T& self, py::object image, double timeout)
          { return wait_target(self.target(), image, timeout); }, py::arg("image"),
          py::arg("timeout") = 0.0, "Wait until the image appears; returns the Match.")
      .def(
          "wait_vanish", [](const T& self, py::object image, double timeout)
          { wait_vanish_target(self.target(), image, timeout); }, py::arg("image"),
          py::arg("timeout") = 0.0, "Wait until the image disappears.")
      .def(
          "click", [](const T& self, py::object target)
          { action_target(self.target(), target, Action::click); }, py::arg("target") = py::none(),
          "Click a Match, a Pattern, an image file name, or the region centre.")
      .def(
          "double_click", [](const T& self, py::object target)
          { action_target(self.target(), target, Action::double_click); },
          py::arg("target") = py::none(), "Double-click a Match/Pattern/image name.")
      .def(
          "right_click", [](const T& self, py::object target)
          { action_target(self.target(), target, Action::right_click); },
          py::arg("target") = py::none(), "Right-click a Match/Pattern/image name.")
      .def(
          "hover", [](const T& self, py::object target)
          { action_target(self.target(), target, Action::hover); }, py::arg("target") = py::none(),
          "Move the cursor over a Match/Pattern/image name.")
      .def(
          "type", [](const T& self, const std::string& text) { type_target(self.target(), text); },
          py::arg("text"), "Click the region centre, then type UTF-8 text.")
      .def(
          "paste",
          [](const T& self, const std::string& text) { paste_target(self.target(), text); },
          py::arg("text"), "Paste text (v1: same as type, no clipboard backend yet).")
      .def(
          "get_bounds", [](const T& self) { return rect_dict(self.target().rect); },
          "The region rectangle as a dict {x, y, w, h}.")
      .def("__repr__",
           [label](const T& self)
           {
             const Rect rect = self.target().rect;
             return std::string{label} + "(" + std::to_string(rect.x) + ", " +
                    std::to_string(rect.y) + ", " + std::to_string(rect.w) + ", " +
                    std::to_string(rect.h) + ")";
           });
}

/// @brief 绑定 `Region` 与 `Screen`。
void bind_regions(py::module_& module)
{
  py::class_<PyRegion> region(module, "Region",
                              "A rectangle on screen: capture, find and act inside it.");
  bind_region_api(region, "Region");
  region.def_property_readonly("x", [](const PyRegion& self) { return self.target().rect.x; })
      .def_property_readonly("y", [](const PyRegion& self) { return self.target().rect.y; })
      .def_property_readonly("w", [](const PyRegion& self) { return self.target().rect.w; })
      .def_property_readonly("h", [](const PyRegion& self) { return self.target().rect.h; })
      .def(
          "get_color",
          [](const PyRegion& self)
          {
            RegionTarget centre = self.target();
            centre.rect = Rect{centre.rect.center().x, centre.rect.center().y, 1, 1};
            const PyColor color = color_target(centre);
            return color;
          },
          "Read the colour of the region centre pixel.")
      .def(
          "get_location",
          [](const PyRegion& self)
          {
            const Rect rect = self.target().rect;
            return PyLocation{rect.x, rect.y};
          },
          "The top-left corner as a Location.");

  py::class_<PyScreen> screen(module, "Screen",
                              "The primary monitor: capture, find and act on the whole screen.");
  bind_region_api(screen, "Screen");
  screen.def(py::init<>())
      .def(
          "get_color",
          [](PyScreen& self, int x, int y)
          {
            RegionTarget target = self.target();
            target.rect = Rect{x, y, 1, 1};
            return color_target(target);
          },
          py::arg("x"), py::arg("y"), "Read the colour of a logical pixel.")
      .def(
          "region",
          [](PyScreen& self, int x, int y, int w, int h)
          {
            PyRegion region;
            region.region = self.target();
            region.region.rect = Rect{x, y, w, h};
            return region;
          },
          py::arg("x"), py::arg("y"), py::arg("w"), py::arg("h"),
          "Return a Region inside this screen.")
      .def("get_number", [](const PyScreen&) { return 0; }, "The monitor number (always 0 in v1).");
}

/// @brief `Settings` 的静态属性访问器绑定。
struct SettingsTag
{
};

/// @brief `ImagePath` 的静态方法绑定。
struct ImagePathTag
{
};

/// @brief `Key` 的常量容器标记类型（不实例化，只挂类属性）。
struct KeyTag
{
};

/// @brief `KeyModifier` 的常量容器标记类型。
struct KeyModifierTag
{
};

/// @brief 修改设置的样板代码：copy → mutate → apply（apply 会重建 Screen）。
template <class Fn> void mutate_settings(Fn&& mutate)
{
  Settings next = runtime().settings_copy();
  mutate(next);
  runtime().set_settings(std::move(next));
}

/**
 * @brief 写入一个毫秒时序属性；越界抛 Python `ValueError`（不在 Python 侧静默钳制）。
 *
 * 读盘路径的越界值是"钳制 + warning"（文件可能来自旧/手写版本，不能因此拒绝启动），
 * 但 Python 赋值是显式 API 调用，直接报错更能让脚本作者发现错误。
 *
 * @param value  毫秒值。
 * @param member 目标字段。
 * @param name   属性名（错误信息用）。
 */
void set_input_timing_property(int value, int Settings::* member, const char* name)
{
  if (value < kMinInputTimingMs || value > kMaxInputTimingMs)
  {
    throw py::value_error(std::string{name} + " must be in [0, 5000] ms, got " +
                          std::to_string(value));
  }
  mutate_settings([value, member](Settings& settings) { settings.*member = value; });
}

/// @brief 绑定 `Settings`（类属性，读写 runtime settings）。
///
/// 属性与 docs/03-architecture.md §9 的 settings.json 键一一对应；setter 走
/// copy-modify-apply，重建 `Screen` 让新的阈值/搜索路径/输入时序立即生效。
/// 八个 `*Ms` 属性是整数毫秒，范围 0–5000，越界抛 `ValueError`；旧的
/// `MoveMouseDelay`/`ClickDelay`（秒）保留读写，只作兼容镜像。
void bind_settings(py::module_& module)
{
  py::class_<SettingsTag>(module, "Settings",
                          "Global settings (static properties, like SikuliX Settings).\n\n"
                          "MinSimilarity, MoveMouseDelay, ClickDelay, WaitScanRate,\n"
                          "AutoWaitTimeout, OcrLanguage, MouseMoveDelayMs, MouseClickHoldMs,\n"
                          "MouseDoubleClickIntervalMs, MousePostClickDelayMs, KeyPressDurationMs,\n"
                          "KeyIntervalMs, TextTypingIntervalMs, ScrollDelayMs.")
      .def_property_static(
          "MinSimilarity", [](py::object) { return runtime().settings().min_similarity; },
          [](py::object, double value)
          { mutate_settings([value](Settings& settings) { settings.min_similarity = value; }); })
      .def_property_static(
          "MoveMouseDelay", [](py::object) { return runtime().settings().move_mouse_delay; },
          [](py::object, double value)
          { mutate_settings([value](Settings& settings) { settings.move_mouse_delay = value; }); })
      .def_property_static(
          "ClickDelay", [](py::object) { return runtime().settings().click_delay; },
          [](py::object, double value)
          { mutate_settings([value](Settings& settings) { settings.click_delay = value; }); })
      .def_property_static(
          "WaitScanRate", [](py::object) { return runtime().settings().wait_scan_rate; },
          [](py::object, double value)
          { mutate_settings([value](Settings& settings) { settings.wait_scan_rate = value; }); })
      .def_property_static(
          "AutoWaitTimeout", [](py::object) { return runtime().settings().auto_wait_timeout; },
          [](py::object, double value)
          { mutate_settings([value](Settings& settings) { settings.auto_wait_timeout = value; }); })
      .def_property_static(
          "OcrLanguage", [](py::object) { return runtime().settings().ocr_language; },
          [](py::object, const std::string& value)
          { mutate_settings([value](Settings& settings) { settings.ocr_language = value; }); })
      .def_property_static(
          "MouseMoveDelayMs",
          [](py::object) { return runtime().settings().mouse_move_delay_ms; },
          [](py::object, int value)
          { set_input_timing_property(value, &Settings::mouse_move_delay_ms, "MouseMoveDelayMs"); })
      .def_property_static(
          "MouseClickHoldMs",
          [](py::object) { return runtime().settings().mouse_click_hold_ms; },
          [](py::object, int value)
          { set_input_timing_property(value, &Settings::mouse_click_hold_ms, "MouseClickHoldMs"); })
      .def_property_static(
          "MouseDoubleClickIntervalMs",
          [](py::object) { return runtime().settings().mouse_double_click_interval_ms; },
          [](py::object, int value)
          { set_input_timing_property(value, &Settings::mouse_double_click_interval_ms,
                                      "MouseDoubleClickIntervalMs"); })
      .def_property_static(
          "MousePostClickDelayMs",
          [](py::object) { return runtime().settings().mouse_post_click_delay_ms; },
          [](py::object, int value)
          { set_input_timing_property(value, &Settings::mouse_post_click_delay_ms,
                                      "MousePostClickDelayMs"); })
      .def_property_static(
          "KeyPressDurationMs",
          [](py::object) { return runtime().settings().key_press_duration_ms; },
          [](py::object, int value)
          { set_input_timing_property(value, &Settings::key_press_duration_ms,
                                      "KeyPressDurationMs"); })
      .def_property_static(
          "KeyIntervalMs", [](py::object) { return runtime().settings().key_interval_ms; },
          [](py::object, int value)
          { set_input_timing_property(value, &Settings::key_interval_ms, "KeyIntervalMs"); })
      .def_property_static(
          "TextTypingIntervalMs",
          [](py::object) { return runtime().settings().text_typing_interval_ms; },
          [](py::object, int value)
          { set_input_timing_property(value, &Settings::text_typing_interval_ms,
                                      "TextTypingIntervalMs"); })
      .def_property_static(
          "ScrollDelayMs", [](py::object) { return runtime().settings().scroll_delay_ms; },
          [](py::object, int value)
          { set_input_timing_property(value, &Settings::scroll_delay_ms, "ScrollDelayMs"); });
}

/// @brief 绑定 `ImagePath`（静态方法，读写 runtime settings 的 ImagePath）。
void bind_image_path(py::module_& module)
{
  py::class_<ImagePathTag>(module, "ImagePath",
                           "Global image search path (static methods, like SikuliX ImagePath).")
      .def_static(
          "add", [](const std::string& directory) { runtime().add_image_path(directory); },
          py::arg("path"), "Append a directory to the image search path.")
      .def_static(
          "remove", [](const std::string& directory) { runtime().remove_image_path(directory); },
          py::arg("path"), "Remove a directory from the image search path.")
      .def_static(
          "clear", [] { runtime().clear_image_path(); }, "Clear the image search path.")
      .def_static(
          "entries",
          []
          {
            py::list entries;
            for (const std::string& entry : runtime().settings().image_path)
            {
              entries.append(py::str(entry));
            }
            return entries;
          },
          "The image search path, in search order.");
}

/// @brief 绑定 `Key` / `KeyModifier` 常量。
void bind_keys(py::module_& module)
{
  py::class_<KeyTag> key(module, "Key", "Key names usable with key combinations.");
  const auto set = [&key](const std::string& name) { key.attr(name.c_str()) = py::str(name); };

  set("CTRL");
  set("CONTROL");
  set("ALT");
  set("SHIFT");
  set("META");
  set("WIN");
  set("CMD");
  set("ENTER");
  set("ESC");
  set("ESCAPE");
  set("TAB");
  set("SPACE");
  set("BACKSPACE");
  set("DELETE");
  set("INSERT");
  set("HOME");
  set("END");
  set("PAGE_UP");
  set("PAGE_DOWN");
  set("UP");
  set("DOWN");
  set("LEFT");
  set("RIGHT");
  for (int index = 1; index <= 12; ++index)
  {
    const std::string name = "F" + std::to_string(index);
    key.attr(name.c_str()) = py::str(name);
  }

  py::class_<KeyModifierTag> modifier(module, "KeyModifier", "Modifier key names (subset of Key).");
  const auto set_modifier = [&modifier](const std::string& name)
  { modifier.attr(name.c_str()) = py::str(name); };
  set_modifier("CTRL");
  set_modifier("ALT");
  set_modifier("SHIFT");
  set_modifier("META");
}

/// @brief 绑定模块级函数（脚本入口）。
void bind_functions(py::module_& module)
{
  module.def(
      "version", [] { return std::string{visipilot::version_string()}; },
      "Return the VisiPilot version string.");
  module.def(
      "initialize", [](const std::string& settings_path) { runtime().initialize(settings_path); },
      py::arg("settings_path") = "",
      "Create the platform backend and automation runtime. Re-initializing shuts the "
      "previous runtime down first.");
  module.def(
      "shutdown", [] { runtime().shutdown(); },
      "Stop the automation runtime; safe to call repeatedly.");

  module.def(
      "find_in_image",
      [](const std::string& source_path, const std::string& target_path, double similarity,
         const std::string& algorithm)
      {
        Result<Match> match = [&]() -> Result<Match>
        {
          py::gil_scoped_release release;
          return find_in_image_impl(source_path, target_path, similarity, algorithm);
        }();
        if (!match.has_value())
        {
          throw_error(match.error());
        }
        return match_dict(match.value());
      },
      py::arg("source_path"), py::arg("target_path"), py::arg("similarity") = kDefaultSimilarity,
      py::arg("algorithm") = "",
      "Match a template file inside a source image file (no desktop needed).\n\n"
      "algorithm may be 'auto', 'sqdiff', 'ccorr' or 'ccoeff'.");
  module.def(
      "read_text_in_image",
      [](const std::string& path, const std::string& lang)
      {
        Result<std::vector<TextLine>> lines = [&]() -> Result<std::vector<TextLine>>
        {
          py::gil_scoped_release release;
          return read_text_in_image_impl(path, lang);
        }();
        if (!lines.has_value())
        {
          throw_error(lines.error());
        }
        py::list result;
        for (const TextLine& line : lines.value())
        {
          result.append(text_line_dict(line));
        }
        return result;
      },
      py::arg("path"), py::arg("lang") = "eng",
      "Run line-level OCR on an image file (no desktop needed).");

  module.def(
      "capture",
      [](const std::string& path)
      {
        ScreenRef ref = runtime().require_screen();
        return capture_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, path);
      },
      py::arg("path") = "", "Capture the primary screen; save it as PNG when path is set.");
  module.def(
      "find",
      [](py::object image, const std::string& algorithm)
      {
        ScreenRef ref = runtime().require_screen();
        return find_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, image,
                           algorithm);
      },
      py::arg("image"), py::arg("algorithm") = "",
      "Find the best match on the primary screen (optional algorithm).");
  module.def(
      "find_all",
      [](py::object image, const std::string& algorithm)
      {
        ScreenRef ref = runtime().require_screen();
        return find_all_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, image,
                               algorithm);
      },
      py::arg("image"), py::arg("algorithm") = "",
      "Find every match on the primary screen (optional algorithm).");
  module.def(
      "exists",
      [](py::object image, double timeout, const std::string& algorithm)
      {
        ScreenRef ref = runtime().require_screen();
        return exists_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, image, timeout,
                             algorithm);
      },
      py::arg("image"), py::arg("timeout") = 0.0, py::arg("algorithm") = "",
      "True when the image is on the primary screen.");
  module.def(
      "wait",
      [](py::object image, double timeout, const std::string& algorithm)
      {
        ScreenRef ref = runtime().require_screen();
        return wait_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, image, timeout,
                           algorithm);
      },
      py::arg("image"), py::arg("timeout") = 0.0, py::arg("algorithm") = "",
      "Wait until the image appears.");
  module.def(
      "wait_vanish",
      [](py::object image, double timeout, const std::string& algorithm)
      {
        ScreenRef ref = runtime().require_screen();
        wait_vanish_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, image, timeout,
                           algorithm);
      },
      py::arg("image"), py::arg("timeout") = 0.0, py::arg("algorithm") = "",
      "Wait until the image disappears.");
  module.def(
      "click",
      [](py::object image, const std::string& algorithm)
      {
        ScreenRef ref = runtime().require_screen();
        action_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, image, Action::click,
                      algorithm);
      },
      py::arg("image"), py::arg("algorithm") = "",
      "Click a Match, Pattern or image name on the primary screen.");
  module.def(
      "double_click",
      [](py::object image, const std::string& algorithm)
      {
        ScreenRef ref = runtime().require_screen();
        action_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, image,
                      Action::double_click, algorithm);
      },
      py::arg("image"), py::arg("algorithm") = "", "Double-click a Match, Pattern or image name.");
  module.def(
      "right_click",
      [](py::object image, const std::string& algorithm)
      {
        ScreenRef ref = runtime().require_screen();
        action_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, image,
                      Action::right_click, algorithm);
      },
      py::arg("image"), py::arg("algorithm") = "", "Right-click a Match, Pattern or image name.");
  module.def(
      "hover",
      [](py::object image, const std::string& algorithm)
      {
        ScreenRef ref = runtime().require_screen();
        action_target(RegionTarget{ref, ref.screen->getBounds(), fs::path{}}, image, Action::hover,
                      algorithm);
      },
      py::arg("image"), py::arg("algorithm") = "",
      "Move the cursor over a Match, Pattern or image name.");
  module.def("type_text", &type_global, py::arg("text"),
             "Type UTF-8 text into the focused window (no click).");
  module.def("paste", &type_global, py::arg("text"),
             "Paste text into the focused window (v1: same as type_text).");
  module.def(
      "read_text",
      [](py::object region)
      {
        const RegionTarget target = target_from_region(region);
        const std::string lang = runtime().settings().ocr_language;
        Result<std::string> text = [&]() -> Result<std::string>
        {
          py::gil_scoped_release release;
          return read_text_impl(target, lang);
        }();
        if (!text.has_value())
        {
          throw_error(text.error());
        }
        return text.value();
      },
      py::arg("region") = py::none(),
      "OCR the given Region (or the whole screen) and return the text.");
  module.def(
      "read_text_lines",
      [](py::object region)
      {
        const RegionTarget target = target_from_region(region);
        const std::string lang = runtime().settings().ocr_language;
        Result<std::vector<TextLine>> lines = [&]() -> Result<std::vector<TextLine>>
        {
          py::gil_scoped_release release;
          return ocr_region_impl(target, lang);
        }();
        if (!lines.has_value())
        {
          throw_error(lines.error());
        }
        py::list result;
        for (const TextLine& line : lines.value())
        {
          result.append(text_line_dict(line));
        }
        return result;
      },
      py::arg("region") = py::none(),
      "OCR the given Region (or the whole screen) and return line dicts.");
  module.def(
      "find_text",
      [](const std::string& needle, py::object region)
      {
        const RegionTarget target = target_from_region(region);
        const std::string lang = runtime().settings().ocr_language;
        Result<TextLine> line = [&]() -> Result<TextLine>
        {
          py::gil_scoped_release release;
          return find_text_impl(target, needle, lang);
        }();
        if (!line.has_value())
        {
          throw_error(line.error());
        }
        Match match;
        match.rect = line.value().rect;
        match.score = line.value().confidence / 100.0;
        ScreenRef ref = target.ref;
        return py::cast(make_py_match(match, ref));
      },
      py::arg("text"), py::arg("region") = py::none(),
      "Find the first OCR line containing the given text.");

  module.attr("__version__") = py::str(std::string{visipilot::version_string()});
}

/// @brief Python 解释器退出时停止自动化线程（不触碰任何 Python API）。
void at_exit_shutdown()
{
  runtime().shutdown();
}

} // namespace

} // namespace visipilot::py

/**
 * @brief 扩展模块入口：`import _visipilot`。
 * @param m 模块对象。
 */
PYBIND11_MODULE(_visipilot, m)
{
  m.doc() = "VisiPilot Python bindings: SikuliX-compatible screen automation.";

  visipilot::py::create_exceptions(m);
  pybind11::register_exception_translator(&visipilot::py::translate_visipilot_error);

  visipilot::py::bind_value_types(m);
  visipilot::py::bind_pattern(m);
  visipilot::py::bind_match(m);
  visipilot::py::bind_regions(m);
  visipilot::py::bind_settings(m);
  visipilot::py::bind_image_path(m);
  visipilot::py::bind_keys(m);
  visipilot::py::bind_functions(m);

  (void)Py_AtExit(&visipilot::py::at_exit_shutdown);
}
