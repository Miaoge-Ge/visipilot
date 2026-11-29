file(GLOB VISIPILOT_UNIT_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/unit/*.cpp")

add_executable(visipilot_tests ${VISIPILOT_UNIT_TEST_SOURCES})
target_link_libraries(visipilot_tests PRIVATE visipilot::core visipilot::platform Catch2::Catch2WithMain)

visipilot_apply_warnings(visipilot_tests)

include(Catch)
catch_discover_tests(visipilot_tests)

# Step 12 CLI logic is exercised in-process (no spawning, no std::cout redirection).
add_executable(visipilot_cli_tests "${CMAKE_CURRENT_SOURCE_DIR}/cli/cli_test.cpp")
target_link_libraries(visipilot_cli_tests PRIVATE visipilot::cli Catch2::Catch2WithMain)
visipilot_apply_warnings(visipilot_cli_tests)
catch_discover_tests(visipilot_cli_tests TEST_PREFIX "cli_unit.")

# Integration tests need an interactive desktop; they call Catch2 SKIP (exit 4)
# when VISIPILOT_IT is unset or the desktop cannot be driven. Catch.cmake already
# registers SKIP_RETURN_CODE 4 for every discovered test.
file(GLOB VISIPILOT_INTEGRATION_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/integration/*.cpp"
)
if(VISIPILOT_INTEGRATION_SOURCES)
  add_executable(visipilot_integration ${VISIPILOT_INTEGRATION_SOURCES})
  target_link_libraries(visipilot_integration PRIVATE
    visipilot::core visipilot::platform Catch2::Catch2WithMain)
  visipilot_apply_warnings(visipilot_integration)
  catch_discover_tests(visipilot_integration TEST_PREFIX "integration.")
endif()

# Run the real executable so the user-visible version banner stays covered.
add_test(NAME cli.version COMMAND visipilot_cli --version)
set_tests_properties(cli.version PROPERTIES
  PASS_REGULAR_EXPRESSION "visipilot [0-9]+\\.[0-9]+\\.[0-9]+"
  TIMEOUT 30
)

# --help and the no-argument path must both print usage; without these the
# help branch (and print_help) stays uncovered.
add_test(NAME cli.help COMMAND visipilot_cli --help)
set_tests_properties(cli.help PROPERTIES
  PASS_REGULAR_EXPRESSION "Usage: visipilot"
  TIMEOUT 30
)

add_test(NAME cli.no_args COMMAND visipilot_cli)
set_tests_properties(cli.no_args PROPERTIES
  PASS_REGULAR_EXPRESSION "Usage: visipilot"
  TIMEOUT 30
)

# Short forms cover the second operand of each `||`.
add_test(NAME cli.short_version COMMAND visipilot_cli -v)
set_tests_properties(cli.short_version PROPERTIES
  PASS_REGULAR_EXPRESSION "visipilot [0-9]+\\.[0-9]+\\.[0-9]+"
  TIMEOUT 30
)

# Step 12 adds the subcommand spelling on top of the global flag.
add_test(NAME cli.version_subcommand COMMAND visipilot_cli version)
set_tests_properties(cli.version_subcommand PROPERTIES
  PASS_REGULAR_EXPRESSION "visipilot [0-9]+\\.[0-9]+\\.[0-9]+ \\([^)]+\\)"
  TIMEOUT 30
)

add_test(NAME cli.find_help COMMAND visipilot_cli find --help)
set_tests_properties(cli.find_help PROPERTIES
  PASS_REGULAR_EXPRESSION "Usage: find"
  TIMEOUT 30
)

add_test(NAME cli.short_help COMMAND visipilot_cli -h)
set_tests_properties(cli.short_help PROPERTIES
  PASS_REGULAR_EXPRESSION "Usage: visipilot"
  TIMEOUT 30
)

add_test(
  NAME cli.too_many
  COMMAND ${CMAKE_COMMAND}
          "-DVISIPILOT_CLI=$<TARGET_FILE:visipilot_cli>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/cli_too_many.cmake"
)
set_tests_properties(cli.too_many PROPERTIES TIMEOUT 30)

# The CLI contract for Step 1: unknown options exit with code 2.
add_test(
  NAME cli.unknown_argument
  COMMAND ${CMAKE_COMMAND}
          "-DVISIPILOT_CLI=$<TARGET_FILE:visipilot_cli>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/cli_unknown_argument.cmake"
)
set_tests_properties(cli.unknown_argument PROPERTIES TIMEOUT 30)

# Step 13: the Python bindings are plain Python scripts (no pytest dependency).
# `visipilot` is importable because src/py copies the package next to _visipilot.pyd;
# the fake backend keeps `initialize()` off the real desktop.
if(TARGET visipilot_py AND Python3_Interpreter_FOUND)
  if(WIN32)
    add_test(NAME cli.python_process
      COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/cli/test_process_cli.py"
              --cli $<TARGET_FILE:visipilot_cli>)
    get_filename_component(VISIPILOT_COMPILER_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
    set_tests_properties(cli.python_process PROPERTIES TIMEOUT 120
      ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${VISIPILOT_COMPILER_BIN}")
  endif()
  foreach(visipilot_python_test basic runner sikuli_shim assets script_api)
    add_test(
      NAME python.${visipilot_python_test}
      COMMAND ${CMAKE_COMMAND} -E env
              "PYTHONPATH=$<TARGET_FILE_DIR:visipilot_py>"
              "VISIPILOT_BACKEND=fake"
              ${Python3_EXECUTABLE}
              "${CMAKE_CURRENT_SOURCE_DIR}/python/test_${visipilot_python_test}.py"
    )
    set_tests_properties(python.${visipilot_python_test} PROPERTIES
      TIMEOUT 300
      SKIP_RETURN_CODE 77
    )
  endforeach()
endif()

# Step 14: the migration tool is stdlib-only, so its test does not depend on the
# bindings target; it only needs a Python 3 interpreter. Run from the repository
# root so the tool and sample paths resolve as documented.
if(Python3_Interpreter_FOUND)
  add_test(
    NAME python.migrate
    COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/python/test_migrate.py"
  )
  set_tests_properties(python.migrate PROPERTIES
    TIMEOUT 300
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
  )
endif()

# Step 20: a fast, desktop-free bench smoke. It uses the fake capture frame and a
# couple of iterations so CTest stays in seconds; the real numbers come from a
# manual `visipilot_bench capture --backend win32` run on the release build.
if(TARGET visipilot_bench)
  add_test(
    NAME bench.smoke
    COMMAND ${CMAKE_COMMAND} -E env
            "TEMP=${CMAKE_BINARY_DIR}/tmp"
            "TMP=${CMAKE_BINARY_DIR}/tmp"
            $<TARGET_FILE:visipilot_bench>
            all --iterations 2 --backend fake --json
  )
  set_tests_properties(bench.smoke PROPERTIES
    TIMEOUT 300
    PASS_REGULAR_EXPRESSION "\"results\""
  )
endif()

# Step 17/18: the Qt IDE is a separate executable built with Qt's MinGW
# toolchain (MSVCRT); it links no visipilot:: target. The tests run offscreen so
# CTest works without a desktop, PATH only needs the Qt runtime directory (the
# MinGW runtime is copied next to the executable by src/ide/CMakeLists.txt), and
# temporary files stay inside the build tree.
if(TARGET visipilot_ide)
  set(VISIPILOT_IDE_PATH_MODS
    "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
  )
  # QTemporaryDir honours TMPDIR/TEMP/TMP; point them inside the build tree so
  # the tests never depend on the host's temporary-directory permissions.
  set(VISIPILOT_IDE_TEST_TMP "${CMAKE_BINARY_DIR}/tmp")
  file(MAKE_DIRECTORY "${VISIPILOT_IDE_TEST_TMP}")
  set(VISIPILOT_IDE_TEST_ENV
    "QT_QPA_PLATFORM=offscreen"
    "QT_QPA_FONTDIR=C:/Windows/Fonts"
    "TEMP=${VISIPILOT_IDE_TEST_TMP}"
    "TMP=${VISIPILOT_IDE_TEST_TMP}"
    "TMPDIR=${VISIPILOT_IDE_TEST_TMP}"
  )

  add_test(
    NAME ide.smoke
    COMMAND ${CMAKE_COMMAND} -E env
            ${VISIPILOT_IDE_TEST_ENV}
            $<TARGET_FILE:visipilot_ide>
            --self-test
  )
  set_tests_properties(ide.smoke PROPERTIES
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${VISIPILOT_IDE_PATH_MODS}"
  )

  if(TARGET visipilot_launcher)
    add_test(NAME launcher.relative_path
      COMMAND ${CMAKE_COMMAND} "-DLAUNCHER=$<TARGET_FILE:visipilot_launcher>"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/launcher/relative_path.cmake")
    set_tests_properties(launcher.relative_path PROPERTIES
      ENVIRONMENT "${VISIPILOT_IDE_TEST_ENV}"
      ENVIRONMENT_MODIFICATION "${VISIPILOT_IDE_PATH_MODS}"
      WORKING_DIRECTORY "${VISIPILOT_IDE_TEST_TMP}"
      TIMEOUT 45)
  endif()

  # Step 18/22: editor serialization round trip (inline image object <-> quoted
  # path, Chinese and space-containing paths) plus the Step 22 image-height cap,
  # Pattern(...) settings, image-settings dialog, closable welcome tab, file
  # explorer and capture-hides-IDE checks.
  add_test(
    NAME ide.editor
    COMMAND ${CMAKE_COMMAND} -E env
            ${VISIPILOT_IDE_TEST_ENV}
            $<TARGET_FILE:visipilot_ide>
            --self-test-editor
  )
  set_tests_properties(ide.editor PROPERTIES
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${VISIPILOT_IDE_PATH_MODS}"
  )

  # Step 18: real Python child process through ScriptRunner. The built bindings
  # live in the engine's build tree (UCRT), a different build directory from
  # this Qt-only IDE, so point PYTHONPATH at it explicitly.
  set(VISIPILOT_IDE_PYTHON_BINDINGS_DIR
      "${CMAKE_BINARY_DIR}/src/py"
      CACHE PATH "PYTHONPATH used by the ide.run CTest")
  add_test(
    NAME ide.run
    COMMAND ${CMAKE_COMMAND} -E env
            ${VISIPILOT_IDE_TEST_ENV}
            "VISIPILOT_PYTHONPATH=${VISIPILOT_IDE_PYTHON_BINDINGS_DIR}"
            "VISIPILOT_TEST_PYTHON=python"
            $<TARGET_FILE:visipilot_ide>
            --self-test-run
  )
  set_tests_properties(ide.run PROPERTIES
    TIMEOUT 120
    ENVIRONMENT_MODIFICATION "${VISIPILOT_IDE_PATH_MODS}"
  )

  # Step 18: the actual Run action in MainWindow, through the console dock and
  # the real Python child process.
  add_test(
    NAME ide.window
    COMMAND ${CMAKE_COMMAND} -E env
            ${VISIPILOT_IDE_TEST_ENV}
            "VISIPILOT_PYTHONPATH=${VISIPILOT_IDE_PYTHON_BINDINGS_DIR}"
            "VISIPILOT_TEST_PYTHON=python"
            $<TARGET_FILE:visipilot_ide>
            --self-test-window
  )
  set_tests_properties(ide.window PROPERTIES
    TIMEOUT 120
    ENVIRONMENT_MODIFICATION "${VISIPILOT_IDE_PATH_MODS}"
  )

  # Step 19: global hotkeys. Registers the configured defaults (falling back to
  # a free sequence if the host already owns one), verifies conflict detection,
  # re-binding preservation and cleanup. Offscreen keeps this desktop-free.
  add_test(
    NAME ide.hotkey
    COMMAND ${CMAKE_COMMAND} -E env
            ${VISIPILOT_IDE_TEST_ENV}
            $<TARGET_FILE:visipilot_ide>
            --self-test-hotkey
  )
  set_tests_properties(ide.hotkey PROPERTIES
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${VISIPILOT_IDE_PATH_MODS}"
  )

  # Step 19: virtual-desktop union (negative coordinates), cross-screen
  # stitching and PNG save, all with synthetic screen grabs so no real desktop
  # is captured under the offscreen platform.
  add_test(
    NAME ide.overlay
    COMMAND ${CMAKE_COMMAND} -E env
            ${VISIPILOT_IDE_TEST_ENV}
            $<TARGET_FILE:visipilot_ide>
            --self-test-overlay
  )
  set_tests_properties(ide.overlay PROPERTIES
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${VISIPILOT_IDE_PATH_MODS}"
  )

  # Step 19: EnumWindows enumeration and construction/refresh of the
  # application-window dialog. No window is focused or closed by the test.
  add_test(
    NAME ide.app
    COMMAND ${CMAKE_COMMAND} -E env
            ${VISIPILOT_IDE_TEST_ENV}
            $<TARGET_FILE:visipilot_ide>
            --self-test-app
  )
  set_tests_properties(ide.app PROPERTIES
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${VISIPILOT_IDE_PATH_MODS}"
  )
endif()
