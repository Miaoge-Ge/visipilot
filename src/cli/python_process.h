#pragma once

#include <ostream>
#include <string>
#include <vector>

namespace visipilot::cli
{
// Start an executable with CRT argv semantics. With capture enabled stdout and stderr
// are drained together, up to a bounded number of bytes retained in `output`.
struct ChildResult
{
  int exit_code = 1;
  std::string output;
  std::string error;
  bool truncated = false;
};

ChildResult launch_python(const std::wstring& program, const std::vector<std::wstring>& arguments,
                          bool capture);
} // namespace visipilot::cli
