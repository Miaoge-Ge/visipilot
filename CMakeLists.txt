cmake_minimum_required(VERSION 3.25)

project(visipilot VERSION 0.2.0 LANGUAGES CXX)

# Shared warning flags for every first-party target.
include(cmake/CompilerWarnings.cmake)

# Stage marker printed by `visipilot --version`; release builds pass the concrete
# release stage so the banner and package metadata stay in sync.
set(VISIPILOT_VERSION_STAGE "0.2" CACHE STRING "Development stage shown by visipilot --version")

option(VISIPILOT_BUILD_TESTS "Build the CTest unit tests" ON)
option(VISIPILOT_ENABLE_COVERAGE "Instrument first-party code for gcov coverage" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Single-config generators such as Ninja need an explicit build type; default to
# Debug so `cmake -S . -B build` still produces debuggable artifacts.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)
endif()

if(VISIPILOT_ENABLE_COVERAGE)
  if(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
    add_compile_options(--coverage -O0 -g)
    add_link_options(--coverage)
  else()
    message(WARNING "VISIPILOT_ENABLE_COVERAGE=ON requires GCC or Clang; ignored for "
                    "${CMAKE_CXX_COMPILER_ID}")
  endif()
endif()

# Install layout helpers (docs/03-architecture.md section 10). Rules are applied
# at the bottom of this file, after the targets exist.
include(cmake/InstallLayout.cmake)

# Vendored third-party headers (bootstrap path; see third_party/README.md).
# vcpkg remains the target for a real MSVC build, but the current host has no
# vcpkg/MSVC, so the checked-in headers are the working dependency source.
add_library(visipilot_third_party INTERFACE)
target_include_directories(visipilot_third_party INTERFACE
  "${CMAKE_SOURCE_DIR}/third_party/cli11"
  "${CMAKE_SOURCE_DIR}/third_party/json"
  "${CMAKE_SOURCE_DIR}/third_party/spdlog/include"
)

if(VISIPILOT_BUILD_TESTS)
  add_subdirectory(third_party/catch2)
endif()

# Optional OpenCV. The bootstrap in tools/env builds it under
# build/_deps/mingw1310 together with the other native dependencies; a
# system-wide/installed OpenCV can be supplied through VISIPILOT_OPENCV_ROOT (or
# the standard OpenCV_DIR) instead.
option(VISIPILOT_WITH_OPENCV "Enable OpenCV-backed image operations" ON)
set(VISIPILOT_DEPS_ROOT "${CMAKE_SOURCE_DIR}/build/_deps/mingw1310"
    CACHE PATH "Unified native dependency root (OpenCV, Tesseract, Leptonica)")
set(VISIPILOT_OPENCV_ROOT "" CACHE PATH "OpenCV build or install prefix")
if(VISIPILOT_WITH_OPENCV)
  if(NOT VISIPILOT_OPENCV_ROOT
     AND EXISTS "${VISIPILOT_DEPS_ROOT}/opencv-build/OpenCVConfig.cmake")
    set(VISIPILOT_OPENCV_ROOT "${VISIPILOT_DEPS_ROOT}/opencv-build"
        CACHE PATH "OpenCV build or install prefix" FORCE)
  elseif(NOT VISIPILOT_OPENCV_ROOT
         AND EXISTS "${CMAKE_SOURCE_DIR}/build/_deps/opencv-build/OpenCVConfig.cmake")
    set(VISIPILOT_OPENCV_ROOT "${CMAKE_SOURCE_DIR}/build/_deps/opencv-build"
        CACHE PATH "OpenCV build or install prefix" FORCE)
  endif()
  if(VISIPILOT_OPENCV_ROOT)
    set(OpenCV_DIR "${VISIPILOT_OPENCV_ROOT}" CACHE PATH "OpenCV package directory" FORCE)
  endif()
  find_package(OpenCV QUIET COMPONENTS core imgproc imgcodecs)
  if(OpenCV_FOUND)
    message(STATUS "OpenCV ${OpenCV_VERSION} found at ${OpenCV_DIR}")
  else()
    message(WARNING "OpenCV not found; image loading and matching will not build")
  endif()
endif()

# Optional Tesseract + Leptonica. Both come from the same dependency bootstrap;
# an installed pair can be supplied through VISIPILOT_TESSERACT_ROOT and
# VISIPILOT_LEPTONICA_ROOT.
option(VISIPILOT_WITH_TESSERACT "Enable Tesseract OCR" ON)
set(VISIPILOT_TESSERACT_ROOT "" CACHE PATH "Tesseract install prefix")
set(VISIPILOT_LEPTONICA_ROOT "" CACHE PATH "Leptonica install prefix")
set(VISIPILOT_TESSDATA_DIR "" CACHE PATH "tessdata directory")
if(VISIPILOT_WITH_TESSERACT)
  if(NOT VISIPILOT_TESSERACT_ROOT
     AND EXISTS "${VISIPILOT_DEPS_ROOT}/tesseract-install")
    set(VISIPILOT_TESSERACT_ROOT "${VISIPILOT_DEPS_ROOT}/tesseract-install"
        CACHE PATH "Tesseract install prefix" FORCE)
  elseif(NOT VISIPILOT_TESSERACT_ROOT
         AND EXISTS "${CMAKE_SOURCE_DIR}/build/_deps/tesseract-install")
    set(VISIPILOT_TESSERACT_ROOT "${CMAKE_SOURCE_DIR}/build/_deps/tesseract-install"
        CACHE PATH "Tesseract install prefix" FORCE)
  endif()
  if(NOT VISIPILOT_LEPTONICA_ROOT
     AND EXISTS "${VISIPILOT_DEPS_ROOT}/leptonica-install")
    set(VISIPILOT_LEPTONICA_ROOT "${VISIPILOT_DEPS_ROOT}/leptonica-install"
        CACHE PATH "Leptonica install prefix" FORCE)
  elseif(NOT VISIPILOT_LEPTONICA_ROOT
         AND EXISTS "${CMAKE_SOURCE_DIR}/build/_deps/leptonica-install")
    set(VISIPILOT_LEPTONICA_ROOT "${CMAKE_SOURCE_DIR}/build/_deps/leptonica-install"
        CACHE PATH "Leptonica install prefix" FORCE)
  endif()
  if(VISIPILOT_TESSERACT_ROOT)
    list(APPEND CMAKE_PREFIX_PATH "${VISIPILOT_TESSERACT_ROOT}")
  endif()
  if(VISIPILOT_LEPTONICA_ROOT)
    list(APPEND CMAKE_PREFIX_PATH "${VISIPILOT_LEPTONICA_ROOT}")
  endif()
  find_package(Tesseract CONFIG QUIET)
  find_package(Leptonica CONFIG QUIET)
  if(Tesseract_FOUND AND Leptonica_FOUND)
    message(STATUS "Tesseract ${Tesseract_VERSION} found at ${VISIPILOT_TESSERACT_ROOT}")
    if(NOT VISIPILOT_TESSDATA_DIR
       AND EXISTS "${VISIPILOT_DEPS_ROOT}/tessdata")
      set(VISIPILOT_TESSDATA_DIR "${VISIPILOT_DEPS_ROOT}/tessdata"
          CACHE PATH "tessdata directory" FORCE)
    elseif(NOT VISIPILOT_TESSDATA_DIR
           AND EXISTS "${CMAKE_SOURCE_DIR}/build/_deps/tessdata")
      set(VISIPILOT_TESSDATA_DIR "${CMAKE_SOURCE_DIR}/build/_deps/tessdata"
          CACHE PATH "tessdata directory" FORCE)
    endif()
  else()
    message(WARNING "Tesseract/Leptonica not found; OCR will not build")
  endif()
endif()

add_subdirectory(src/core)
add_subdirectory(src/platform)

# Step 20 performance baseline (docs/03 §13). Optional so a minimal engine build
# can skip it; the portable package never ships the executable.
option(VISIPILOT_BUILD_BENCH "Build the visipilot_bench performance baseline" ON)
if(VISIPILOT_BUILD_BENCH)
  add_subdirectory(src/bench)
endif()

add_subdirectory(src/cli)

# Step 21: GUI-subsystem launcher (VisiPilot.exe) that starts the console IDE with
# no console window. It links Win32 user32/shell32 only and is independent of
# Qt and the engine targets, so it can be built on its own.
if(WIN32)
  add_subdirectory(src/launcher)
endif()

# Step 15's MCP stdio server and Step 16's Ed25519 audit journal were removed:
# the product only ships the engine CLI, the Python bindings and the Qt IDE.

# Optional Python bindings (Step 13). Everything is skipped with a warning when
# the interpreter/headers or the vendored pybind11 config is unavailable, so the
# C++ build keeps working on machines without a Python development install.
option(VISIPILOT_WITH_PYTHON "Build the _visipilot pybind11 extension" ON)
set(VISIPILOT_PYBIND11_DIR
    "${CMAKE_SOURCE_DIR}/third_party/pybind11-install/pybind11/share/cmake/pybind11"
    CACHE PATH "Directory containing pybind11Config.cmake")
if(VISIPILOT_WITH_PYTHON)
  find_package(Python3 COMPONENTS Interpreter Development.Module QUIET)
  if(Python3_FOUND)
    if(EXISTS "${VISIPILOT_PYBIND11_DIR}/pybind11Config.cmake")
      set(pybind11_DIR "${VISIPILOT_PYBIND11_DIR}"
          CACHE PATH "Directory containing pybind11Config.cmake" FORCE)
    endif()
    find_package(pybind11 CONFIG QUIET)
  endif()
  if(NOT Python3_FOUND)
    message(WARNING "Python3 (Interpreter + Development.Module) not found; "
                    "skipping src/py")
  elseif(NOT pybind11_FOUND)
    message(WARNING "pybind11 not found at '${VISIPILOT_PYBIND11_DIR}'; "
                    "skipping src/py")
  endif()
endif()

if(VISIPILOT_WITH_PYTHON AND Python3_FOUND AND pybind11_FOUND)
  add_subdirectory(src/py)
endif()

# The Qt IDE is optional. Build it with the same MinGW toolchain that compiled
# the native dependencies (the mingw1310-debug preset does exactly that); the
# IDE is its own executable and intentionally links no visipilot:: core target.
option(VISIPILOT_WITH_IDE "Build the Qt-based IDE" OFF)
if(VISIPILOT_WITH_IDE)
  find_package(Qt6 QUIET COMPONENTS Widgets)
  if(Qt6_FOUND)
    add_subdirectory(src/ide)
  else()
    message(WARNING "VISIPILOT_WITH_IDE=ON but Qt6 Widgets was not found; set "
                    "CMAKE_PREFIX_PATH to the Qt 6 mingw_64 prefix")
  endif()
endif()

if(VISIPILOT_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# Step 1 ships a single executable. Static libraries are not installed yet.
visipilot_install_executable(visipilot_cli)
