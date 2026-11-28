# visipilot_bench: the release performance baseline from docs/03-architecture.md §13.
#
# The tool links core + platform only (no CLI11 subcommand library, no Qt) and is
# deliberately not installed: it is a developer/CI gate, not part of the portable
# zip (docs/03 §10 lists the shipped layout).

add_executable(visipilot_bench bench.cpp)
target_link_libraries(visipilot_bench PRIVATE visipilot::core visipilot::platform)
target_include_directories(visipilot_bench PRIVATE "${CMAKE_SOURCE_DIR}/src")

visipilot_apply_warnings(visipilot_bench)
