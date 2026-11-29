# Assert that an unknown CLI option exits with code 2. CTest alone can only
# distinguish "zero" from "non-zero", so this tiny CMake script checks the exact
# exit code required by docs/07 Step 1 and docs/03 CLI contracts.

if(NOT DEFINED VISIPILOT_CLI)
  message(FATAL_ERROR "VISIPILOT_CLI is not set")
endif()

execute_process(
  COMMAND "${VISIPILOT_CLI}" --definitely-not-an-option
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout_text
  ERROR_VARIABLE stderr_text
)

if(NOT result EQUAL 2)
  message(FATAL_ERROR
    "expected exit code 2, got '${result}'\nstdout:\n${stdout_text}\nstderr:\n${stderr_text}")
endif()

if(NOT stderr_text MATCHES "unknown argument")
  message(FATAL_ERROR "expected an 'unknown argument' message, got:\n${stderr_text}")
endif()

message(STATUS "unknown argument rejected with exit code 2")
