# Step 13: the `_visipilot` pybind11 extension.
#
# `pybind11_add_module` picks MODULE + the Python include/library flags; we only
# override the file name so `import _visipilot` finds `<dir>/_visipilot.pyd` and copy
# the pure-Python package next to it, making `PYTHONPATH=<dir>` enough to
# `import visipilot`.

pybind11_add_module(visipilot_py MODULE module.cpp)

target_link_libraries(visipilot_py PRIVATE visipilot::core visipilot::platform)

set_target_properties(visipilot_py PROPERTIES
  OUTPUT_NAME _visipilot
  PREFIX ""
  SUFFIX ".pyd"
  DEBUG_POSTFIX ""
)

# The extension is loaded by CPython, which was built with MSVC: link the GCC
# runtime statically or the import fails with "DLL load failed" (verified in
# build/py-probe). Only the C++ runtime is static; python315.dll stays dynamic.
if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
  target_link_options(visipilot_py PRIVATE -static -static-libgcc -static-libstdc++)
endif()

visipilot_apply_warnings(visipilot_py)

# Keep the package layout flat: <target dir>/_visipilot.pyd + visipilot/ + sikuli.py.
add_custom_command(
  TARGET visipilot_py POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${CMAKE_CURRENT_SOURCE_DIR}/visipilot"
          "$<TARGET_FILE_DIR:visipilot_py>/visipilot"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/sikuli.py"
          "$<TARGET_FILE_DIR:visipilot_py>/sikuli.py"
  COMMENT "Copying the visipilot Python package next to _visipilot.pyd"
  VERBATIM
)

# Python sources are not CMake inputs, so POST_BUILD alone leaves a stale
# runner.py/__init__.py when only the .py files change. This ALL target keeps
# the staged package in sync on every build (the package script copies it).
add_custom_target(visipilot_py_package ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${CMAKE_CURRENT_SOURCE_DIR}/visipilot"
          "$<TARGET_FILE_DIR:visipilot_py>/visipilot"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/sikuli.py"
          "$<TARGET_FILE_DIR:visipilot_py>/sikuli.py"
  DEPENDS visipilot_py
  COMMENT "Syncing the visipilot Python package"
  VERBATIM
)
