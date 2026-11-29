#include "cli/python_process.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <windows.h>

namespace visipilot::cli
{
namespace
{
class Handle
{
public:
  Handle() = default;
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  ~Handle() { close(); }
  void close()
  {
    if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    value = nullptr;
  }
  HANDLE value = nullptr;
};

// These are the Windows CRT's quoting rules. Backslashes preceding an embedded
// quote or the closing quote must be doubled before adding the delimiter.
std::wstring quote(const std::wstring& argument)
{
  std::wstring result = L"\"";
  std::size_t slashes = 0;
  for (const auto ch : argument)
  {
    if (ch == L'\\') { ++slashes; continue; }
    result.append(ch == L'"' ? 2 * slashes + 1 : slashes, L'\\');
    result += ch;
    slashes = 0;
  }
  result.append(2 * slashes, L'\\');
  return result + L'"';
}

ChildResult failed(const char* operation)
{
  const auto code = GetLastError();
  return {1, {}, std::string(operation) + " (Windows error " + std::to_string(code) + ")", false};
}
class InheritedHandles
{
public:
  InheritedHandles() = default;
  InheritedHandles(const InheritedHandles&) = delete;
  InheritedHandles& operator=(const InheritedHandles&) = delete;
  ~InheritedHandles()
  {
    if (initialized_) DeleteProcThreadAttributeList(list());
  }
  bool initialize(std::array<HANDLE, 2>& handles)
  {
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    if (!bytes) return false;
    storage_.resize(bytes);
    initialized_ = InitializeProcThreadAttributeList(list(), 1, 0, &bytes) != FALSE;
    return initialized_ && UpdateProcThreadAttribute(list(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                     handles.data(), sizeof(handles), nullptr, nullptr);
  }
  LPPROC_THREAD_ATTRIBUTE_LIST list()
  {
    return reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.data());
  }
private:
  std::vector<std::byte> storage_;
  bool initialized_ = false;
};
} // namespace

ChildResult launch_python(const std::wstring& program, const std::vector<std::wstring>& arguments,
                          bool capture)
{
  std::wstring command = quote(program);
  for (const auto& argument : arguments) command += L" " + quote(argument);
  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = capture ? sizeof(startup) : sizeof(STARTUPINFOW);
  InheritedHandles allowlist;
  std::array<HANDLE, 2> inherited{};
  Handle read_end;
  Handle write_end;
  Handle input;
  if (capture)
  {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    if (!CreatePipe(&read_end.value, &write_end.value, &inherit, 0) ||
        !SetHandleInformation(read_end.value, HANDLE_FLAG_INHERIT, 0))
      return failed("cannot create Python output pipe");
    // Preserve redirected stdin even when the host's own handle is non-inheritable.
    const HANDLE original = GetStdHandle(STD_INPUT_HANDLE);
    if (original && original != INVALID_HANDLE_VALUE)
    {
      if (!DuplicateHandle(GetCurrentProcess(), original, GetCurrentProcess(), &input.value,
                           0, TRUE, DUPLICATE_SAME_ACCESS))
        return failed("cannot pass stdin to Python");
    }
    else
    {
      input.value = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (input.value == INVALID_HANDLE_VALUE) return failed("cannot open empty stdin");
    }
    startup.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.value;
    startup.StartupInfo.hStdOutput = write_end.value;
    startup.StartupInfo.hStdError = write_end.value;
    inherited = {input.value, write_end.value};
    if (!allowlist.initialize(inherited)) return failed("cannot restrict inherited Python handles");
    startup.lpAttributeList = allowlist.list();
  }
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
                      capture ? EXTENDED_STARTUPINFO_PRESENT : 0, nullptr, nullptr,
                      &startup.StartupInfo, &process)) return failed("cannot start Python");
  Handle child;
  child.value = process.hProcess;
  CloseHandle(process.hThread);
  write_end.close();
  ChildResult result;
  if (capture)
  {
    constexpr std::size_t limit = 8U * 1024U * 1024U;
    std::array<char, 32768> buffer{};
    DWORD bytes = 0;
    while (ReadFile(read_end.value, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes, nullptr)
           && bytes != 0)
    {
      const auto retain = std::min<std::size_t>(bytes, limit - result.output.size());
      result.output.append(buffer.data(), retain);
      result.truncated |= retain < bytes;
    }
    read_end.close();
  }
  DWORD code = 1;
  if (WaitForSingleObject(child.value, INFINITE) != WAIT_OBJECT_0 ||
      !GetExitCodeProcess(child.value, &code)) return failed("cannot obtain Python exit status");
  result.exit_code = static_cast<int>(code);
  return result;
}
} // namespace visipilot::cli
