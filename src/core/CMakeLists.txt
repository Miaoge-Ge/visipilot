file(GLOB VISIPILOT_CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

set(VISIPILOT_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")

# version.h is generated so VISIPILOT_VERSION always tracks project(VERSION ...).
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/version.h.in"
  "${VISIPILOT_GENERATED_DIR}/visipilot/core/version.h"
  @ONLY
)

add_library(visipilot_core STATIC ${VISIPILOT_CORE_SOURCES})
add_library(visipilot::core ALIAS visipilot_core)

target_link_libraries(visipilot_core PUBLIC visipilot_third_party)

target_include_directories(visipilot_core
  PUBLIC
    "$<BUILD_INTERFACE:${VISIPILOT_GENERATED_DIR}>"
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>"
)

if(OpenCV_FOUND)
  target_include_directories(visipilot_core PUBLIC ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(visipilot_core PUBLIC ${OpenCV_LIBS})
  target_compile_definitions(visipilot_core PUBLIC VISIPILOT_HAS_OPENCV=1)
endif()

# OCR is intentionally not built in: this target links no OCR runtime, ships no
# language data and compiles no recognizer. The extension point for a future
# pluggable backend is documented in src/core/ocr_provider.h (OcrProvider);
# a backend would be a separate library/plugin that core does not depend on.

visipilot_apply_warnings(visipilot_core)
