# Assert that more than one CLI argument exits with code 2 and explains why.
# CTest alone cannot check an exact exit code, so this script does it.

if(NOT DEFINED VISIPILOT_CLI)
  message(FATAL_ERROR "VISIPILOT_CLI is not set")
endif()

execute_process(
  COMMAND "${VISIPILOT_CLI}" --version --help
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout_text
  ERROR_VARIABLE stderr_text
)

if(NOT result EQUAL 2)
  message(FATAL_ERROR
    "expected exit code 2, got '${result}'\nstdout:\n${stdout_text}\nstderr:\n${stderr_text}")
endif()

if(NOT stderr_text MATCHES "too many arguments")
  message(FATAL_ERROR "expected a 'too many arguments' message, got:\n${stderr_text}")
endif()

message(STATUS "too many arguments rejected with exit code 2")
