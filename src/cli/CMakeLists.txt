file(GLOB VISIPILOT_CLI_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
list(REMOVE_ITEM VISIPILOT_CLI_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp")

# Logic lives in a static library so tests can call run_cli() directly without
# spawning the executable or redirecting std::cout/std::cerr.
add_library(visipilot_cli_lib STATIC ${VISIPILOT_CLI_SOURCES})
add_library(visipilot::cli ALIAS visipilot_cli_lib)

target_link_libraries(visipilot_cli_lib PUBLIC visipilot::core visipilot::platform)
target_include_directories(visipilot_cli_lib
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
)

# CLI11 rebuilds argv from GetCommandLineW on Windows (UTF-8 paths); that uses
# CommandLineToArgvW from shell32.
if(WIN32)
  target_link_libraries(visipilot_cli_lib PUBLIC shell32)
endif()

visipilot_apply_warnings(visipilot_cli_lib)

add_executable(visipilot_cli main.cpp)
set_target_properties(visipilot_cli PROPERTIES OUTPUT_NAME visipilot)

target_link_libraries(visipilot_cli PRIVATE visipilot_cli_lib)

visipilot_apply_warnings(visipilot_cli)
