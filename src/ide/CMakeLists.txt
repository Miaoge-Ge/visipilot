# Qt Widgets IDE.
#
# The IDE is an independent executable: it links Qt6::Widgets and Win32 user32
# only, never visipilot::core or visipilot::platform. Scripts run through Python and
# screenshots use Qt/Win32 directly, so the IDE stays reusable even if the
# engine is built in a different tree.

find_package(Qt6 REQUIRED COMPONENTS Widgets)

qt_standard_project_setup()

qt_add_executable(visipilot_ide
  main.cpp
  mainwindow.h
  project_diagnostics.h
  project_diagnostics.cpp
  welcome_page.cpp
  welcome_page.h
  mainwindow.cpp
  preferences.h
  preferences.cpp
  theme.h
  theme.cpp
  i18n.h
  i18n.cpp
  console.h
  console.cpp
  script_runner.h
  script_runner.cpp
  hotkey.h
  hotkey.cpp
  capture_overlay.h
  capture_overlay.cpp
  app_window.h
  app_window.cpp
  self_test.h
  self_test.cpp
  editor/editor.h
  editor/editor.cpp
  editor/inline_image.h
  editor/inline_image.cpp
  editor/highlighter.h
  editor/highlighter.cpp
)

set_target_properties(visipilot_ide PROPERTIES
  OUTPUT_NAME visipilot-ide
  # Console subsystem keeps the --self-test diagnostics visible to CTest.
  # Step 20 packaging can flip this to a GUI binary for the shipping app.
  WIN32_EXECUTABLE FALSE
)

target_link_libraries(visipilot_ide PRIVATE Qt6::Widgets)

# Step 19 hotkeys and window control call Win32 user32 directly. This is a
# system library, not an visipilot target: the IDE still links Qt only and never
# visipilot::core / visipilot::platform.
if(WIN32)
  target_link_libraries(visipilot_ide PRIVATE user32)
endif()

# Subdirectory sources (editor/) include the shared i18n/theme headers by name.
target_include_directories(visipilot_ide PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_SOURCE_DIR}/src"
  "${CMAKE_BINARY_DIR}/generated"
)

# Copy the MinGW runtime next to the executable so tests/deployment do not have
# to put the Qt compiler directory on PATH.
if(NOT MSVC)
  get_filename_component(VISIPILOT_IDE_MINGW_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
  add_custom_command(TARGET visipilot_ide POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${VISIPILOT_IDE_MINGW_BIN}/libgcc_s_seh-1.dll"
      "${VISIPILOT_IDE_MINGW_BIN}/libstdc++-6.dll"
      "${VISIPILOT_IDE_MINGW_BIN}/libwinpthread-1.dll"
      "$<TARGET_FILE_DIR:visipilot_ide>"
    VERBATIM)
endif()

# -Wall -Wextra without -Werror: Qt headers are not guaranteed warning-clean on
# every toolchain, so a Qt header warning must not break the build. The shared
# visipilot_apply_warnings() helper adds -Werror and is therefore not used here.
if(MSVC)
  target_compile_options(visipilot_ide PRIVATE /W4 /utf-8)
else()
  target_compile_options(visipilot_ide PRIVATE -Wall -Wextra)
endif()
