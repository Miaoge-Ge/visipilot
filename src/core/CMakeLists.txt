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

if(Tesseract_FOUND AND Leptonica_FOUND)
  # Both configs omit INTERFACE_INCLUDE_DIRECTORIES, so add them explicitly.
  target_include_directories(visipilot_core PUBLIC
    ${Tesseract_INCLUDE_DIRS} ${Leptonica_INCLUDE_DIRS})
  target_link_libraries(visipilot_core PUBLIC Tesseract::libtesseract)
  target_compile_definitions(visipilot_core PUBLIC VISIPILOT_HAS_TESSERACT=1)
  if(VISIPILOT_TESSDATA_DIR)
    target_compile_definitions(visipilot_core PUBLIC
      VISIPILOT_DEFAULT_TESSDATA_DIR="${VISIPILOT_TESSDATA_DIR}")
  endif()
endif()

visipilot_apply_warnings(visipilot_core)
