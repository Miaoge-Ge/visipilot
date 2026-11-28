# Uniform warning policy for all first-party targets.
#
# Usage:
#   visipilot_apply_warnings(<target>)
#
# MSVC uses /W4 /WX /permissive- /utf-8; GCC and Clang use the equivalent
# -Wall -Wextra -Wpedantic -Werror. Keep this the single place that decides
# which warnings are fatal.

include_guard(GLOBAL)

function(visipilot_apply_warnings target)
  if(NOT TARGET ${target})
    message(FATAL_ERROR "visipilot_apply_warnings: target '${target}' does not exist")
  endif()

  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8)
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  else()
    message(WARNING "visipilot_apply_warnings: no flag set for compiler "
                    "'${CMAKE_CXX_COMPILER_ID}'; target '${target}' builds without -Werror")
  endif()
endfunction()
