# Root launcher (VisiPilot.exe). A GUI-subsystem shim with no console: it starts
# <root>\bin\visipilot-ide.exe with CREATE_NO_WINDOW, forwards the command line and
# returns the IDE exit code. Only Win32 system libraries are linked; the target
# must not depend on Qt or visipilot::core so it keeps working from the package root.

add_executable(visipilot_launcher WIN32 launcher.cpp)

set_target_properties(visipilot_launcher PROPERTIES
  OUTPUT_NAME VisiPilot
)

target_link_libraries(visipilot_launcher PRIVATE user32 shell32)

target_compile_definitions(visipilot_launcher PRIVATE UNICODE _UNICODE)

# MinGW needs -municode to select the wWinMain/wmain CRT entry point, and a
# static C++ runtime because VisiPilot.exe sits at the package root while the Qt
# runtime DLLs live in bin/ (not on the launcher's DLL search path).
if(MINGW)
  target_link_options(visipilot_launcher PRIVATE
    -municode
    -static
    -static-libgcc
    -static-libstdc++
  )
endif()

visipilot_apply_warnings(visipilot_launcher)
