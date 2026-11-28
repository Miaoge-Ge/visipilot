file(GLOB_RECURSE VISIPILOT_PLATFORM_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
)

add_library(visipilot_platform STATIC ${VISIPILOT_PLATFORM_SOURCES})
add_library(visipilot::platform ALIAS visipilot_platform)

target_link_libraries(visipilot_platform PUBLIC visipilot::core)
target_include_directories(visipilot_platform
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
)

visipilot_apply_warnings(visipilot_platform)
