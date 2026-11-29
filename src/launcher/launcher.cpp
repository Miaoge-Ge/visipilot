// VisiPilot.exe: Win32 GUI launcher for the Qt IDE.
//
// bin/visipilot-ide.exe is a console-subsystem program, so double-clicking it (or
// starting it from Explorer) flashes a console window. This shim is a
// GUI-subsystem executable without any stdout: it locates the packaged IDE at
// <root>\bin\visipilot-ide.exe, prepares the portable-layout environment, starts
// the IDE with CREATE_NO_WINDOW and returns its exit code. Command line
// arguments are forwarded verbatim, which keeps `VisiPilot.exe --self-test`
// usable from CTest and from the package root.
//
// The launcher links Win32 system libraries only (user32 for MessageBoxW,
// shell32 for CommandLineToArgvW); it must never pull in Qt or visipilot::core.

#include <windows.h>
#include <shellapi.h>

#include <string>

namespace
{

constexpr wchar_t kIdeRelativePath[] = L"bin\\visipilot-ide.exe";
// Development fallback: build/<preset>/src/launcher/VisiPilot.exe next to
// build/<preset>/src/ide/visipilot-ide.exe, so `ctest`-style runs work from the
// build tree without staging a package first.
constexpr wchar_t kBuildIdeRelativePath[] = L"src\\ide\\visipilot-ide.exe";

std::wstring joinPath(const std::wstring& base, const wchar_t* relative)
{
  if (base.empty())
  {
    return relative;
  }
  if (base.back() == L'\\' || base.back() == L'/')
  {
    return base + relative;
  }
  return base + L'\\' + relative;
}

bool isFile(const std::wstring& path)
{
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring parentDirectory(const std::wstring& path)
{
  const std::wstring::size_type separator = path.find_last_of(L"\\/");
  if (separator == std::wstring::npos)
  {
    return {};
  }
  if (separator == 0)
  {
    return path.substr(0, 1);
  }
  return path.substr(0, separator);
}

std::wstring executableDirectory()
{
  std::wstring buffer(MAX_PATH, L'\0');
  for (;;)
  {
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0)
    {
      return {};
    }
    if (length < buffer.size())
    {
      buffer.resize(length);
      return parentDirectory(buffer);
    }
    // Truncated: the return value equals the buffer size, so retry with room.
    buffer.resize(buffer.size() * 2);
  }
}

std::wstring environmentValue(const wchar_t* name)
{
  const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
  if (required == 0)
  {
    return {};
  }
  std::wstring value(required, L'\0');
  const DWORD written = GetEnvironmentVariableW(name, value.data(), required);
  if (written == 0 || written >= required)
  {
    return {};
  }
  value.resize(written);
  return value;
}

void prependEnvironmentPath(const wchar_t* name, const std::wstring& prefix)
{
  const std::wstring previous = environmentValue(name);
  std::wstring value = prefix;
  if (!previous.empty())
  {
    value += L';';
    value += previous;
  }
  SetEnvironmentVariableW(name, value.c_str());
}

// Quote one argument using the CommandLineToArgvW / CRT backslash rules so a
// path with spaces or embedded quotes reaches the IDE unchanged.
void appendQuotedArgument(std::wstring& commandLine, const wchar_t* argument)
{
  bool needsQuotes = *argument == L'\0';
  for (const wchar_t* cursor = argument; *cursor != L'\0'; ++cursor)
  {
    if (*cursor == L' ' || *cursor == L'\t' || *cursor == L'"')
    {
      needsQuotes = true;
      break;
    }
  }
  if (!needsQuotes)
  {
    commandLine += argument;
    return;
  }

  commandLine += L'"';
  unsigned int backslashes = 0;
  for (const wchar_t* cursor = argument;; ++cursor)
  {
    if (*cursor == L'\\')
    {
      ++backslashes;
      continue;
    }
    if (*cursor == L'"')
    {
      commandLine.append(static_cast<std::wstring::size_type>(backslashes) * 2 + 1, L'\\');
      commandLine += L'"';
    }
    else if (*cursor == L'\0')
    {
      commandLine.append(static_cast<std::wstring::size_type>(backslashes) * 2, L'\\');
      break;
    }
    else
    {
      commandLine.append(backslashes, L'\\');
      commandLine += *cursor;
    }
    backslashes = 0;
  }
  commandLine += L'"';
}

void showStartupError(const std::wstring& idePath, DWORD error)
{
  wchar_t* systemText = nullptr;
  const DWORD length = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, error, 0, reinterpret_cast<LPWSTR>(&systemText), 0, nullptr);
  std::wstring detail = L"（无法读取系统错误说明）";
  if (length != 0 && systemText != nullptr)
  {
    detail.assign(systemText, length);
  }
  if (systemText != nullptr)
  {
    LocalFree(systemText);
  }

  std::wstring message = L"无法启动 VisiPilot IDE。\n\n";
  message += L"程序路径：\n";
  message += idePath;
  message += L"\n\n错误代码：";
  message += std::to_wstring(error);
  message += L"\n";
  message += detail;
  message += L"\n\nVisiPilot failed to start the IDE.\n"
             L"Check that bin\\visipilot-ide.exe and its Qt DLLs are deployed.";

  MessageBoxW(nullptr, message.c_str(), L"VisiPilot 启动失败 / VisiPilot failed to start",
              MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

struct Layout
{
  std::wstring root;
  std::wstring ide;
};

Layout resolveLayout(const std::wstring& executableDir)
{
  const std::wstring packagedIde = joinPath(executableDir, kIdeRelativePath);
  if (isFile(packagedIde))
  {
    return {executableDir, packagedIde};
  }

  const std::wstring buildRoot = parentDirectory(parentDirectory(executableDir));
  if (!buildRoot.empty())
  {
    const std::wstring buildIde = joinPath(buildRoot, kBuildIdeRelativePath);
    if (isFile(buildIde))
    {
      return {buildRoot, buildIde};
    }
  }

  // The package layout is the documented one; report that path on failure.
  return {executableDir, packagedIde};
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
  const std::wstring executableDir = executableDirectory();
  if (executableDir.empty())
  {
    MessageBoxW(nullptr,
                L"无法确定 VisiPilot.exe 所在目录。\n"
                L"VisiPilot could not determine its own directory.",
                L"VisiPilot 启动失败 / VisiPilot failed to start",
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
  }

  const Layout layout = resolveLayout(executableDir);
  const std::wstring& root = layout.root;

  // Portable-layout environment (equivalent to visipilot-ide.cmd, minus the
  // console). The child inherits these because CreateProcessW receives a null
  // environment block.
  SetEnvironmentVariableW(L"VISIPILOT_PYTHON_DIR", root.c_str());
  SetEnvironmentVariableW(L"VISIPILOT_PYTHONPATH", root.c_str());
  prependEnvironmentPath(L"PYTHONPATH", root);
  prependEnvironmentPath(L"PATH", joinPath(root, L"bin"));

  int argumentCount = 0;
  LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
  std::wstring commandLine;
  appendQuotedArgument(commandLine, layout.ide.c_str());
  if (arguments != nullptr)
  {
    for (int index = 1; index < argumentCount; ++index)
    {
      commandLine += L' ';
      appendQuotedArgument(commandLine, arguments[index]);
    }
    LocalFree(arguments);
  }

  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  const DWORD creationFlags = CREATE_NO_WINDOW;
  // Use the caller's working directory for relative script and output paths.
  // The executable and its runtime lookup paths are already absolute.
  if (CreateProcessW(layout.ide.c_str(), commandLine.data(), nullptr, nullptr, FALSE, creationFlags,
                     nullptr, nullptr, &startup, &process) == FALSE)
  {
    const DWORD error = GetLastError();
    showStartupError(layout.ide, error);
    return 1;
  }

  CloseHandle(process.hThread);
  WaitForSingleObject(process.hProcess, INFINITE);
  DWORD exitCode = 1;
  GetExitCodeProcess(process.hProcess, &exitCode);
  CloseHandle(process.hProcess);
  return static_cast<int>(exitCode);
}
