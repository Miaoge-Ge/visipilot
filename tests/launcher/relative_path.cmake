# A relative path with spaces must be resolved against the launcher's caller.
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef run_id)
set(output "launcher check ${run_id}.png")
execute_process(COMMAND "${LAUNCHER}" --self-test --screenshot "${output}"
                RESULT_VARIABLE result TIMEOUT 30)
if(NOT result STREQUAL "0" OR NOT EXISTS "${output}")
  message(FATAL_ERROR "Launcher failed to create the relative screenshot (exit ${result}).")
endif()
file(READ "${output}" png_header LIMIT 8 HEX)
if(NOT png_header STREQUAL "89504e470d0a1a0a")
  message(FATAL_ERROR "Expected a PNG at ${output}.")
endif()
file(REMOVE "${output}")
