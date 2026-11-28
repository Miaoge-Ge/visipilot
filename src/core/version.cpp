/**
 * @file  version.cpp
 * @brief 版本信息访问器实现。
 */

#include "visipilot/core/version.h"

namespace visipilot
{

std::string_view version_string() noexcept
{
  return VISIPILOT_VERSION;
}

std::string_view version_stage() noexcept
{
  return VISIPILOT_VERSION_STAGE;
}

} // namespace visipilot
