# Install layout shared by every VisiPilot target.
#
# The layout follows docs/03-architecture.md section 10:
#
#   bin/visipilot.exe
#   bin/visipilot-ide.exe
#   python/visipilot_py.pyd
#   python/sikuli.py
#   python/visipilot/runner.py
#   share/visipilot/tessdata/{eng,chi_sim,...}.traineddata
#   share/visipilot/translations/*.qm
#   Qt6*.dll + platforms/ + styles/ + imageformats/
#   opencv_world4xx.dll, tesseract55.dll, leptonica-*.dll, libssl-3-x64.dll ...
#
# Step 1 only needs the rules to exist; the packaging pass (Step 20) fills in the
# runtime dependency collection. Always use the helpers below instead of
# hard-coding destinations in subdirectories.

include_guard(GLOBAL)

set(VISIPILOT_INSTALL_BINDIR "bin" CACHE STRING "Install destination for executables")
set(VISIPILOT_INSTALL_LIBDIR "lib" CACHE STRING "Install destination for development archives")
set(VISIPILOT_INSTALL_PYTHON_DIR "python" CACHE STRING "Install destination for the Python package")
set(VISIPILOT_INSTALL_SHARE_DIR "share/visipilot" CACHE STRING "Install destination for shared data")
set(VISIPILOT_INSTALL_TESSDATA_DIR "${VISIPILOT_INSTALL_SHARE_DIR}/tessdata"
    CACHE STRING "Install destination for Tesseract traineddata")
set(VISIPILOT_INSTALL_TRANSLATIONS_DIR "${VISIPILOT_INSTALL_SHARE_DIR}/translations"
    CACHE STRING "Install destination for Qt .qm files")

# Install an executable into bin/.
#
# @param target Executable target name.
function(visipilot_install_executable target)
  install(TARGETS ${target} RUNTIME DESTINATION "${VISIPILOT_INSTALL_BINDIR}")
endfunction()

# Install a static library into lib/ (development packages only; the portable
# zip does not ship first-party archives).
#
# @param target Static library target name.
function(visipilot_install_static_library target)
  install(TARGETS ${target} ARCHIVE DESTINATION "${VISIPILOT_INSTALL_LIBDIR}")
endfunction()

# Install Python sources into python/.
#
# @param source_dir Directory that contains the .py files; ignored when absent.
function(visipilot_install_python_sources source_dir)
  if(EXISTS "${source_dir}")
    install(DIRECTORY "${source_dir}/"
            DESTINATION "${VISIPILOT_INSTALL_PYTHON_DIR}"
            FILES_MATCHING PATTERN "*.py")
  endif()
endfunction()

# Install OCR language data into share/visipilot/tessdata/.
#
# @param source_dir Directory that contains *.traineddata; ignored when absent.
function(visipilot_install_tessdata source_dir)
  if(EXISTS "${source_dir}")
    install(DIRECTORY "${source_dir}/"
            DESTINATION "${VISIPILOT_INSTALL_TESSDATA_DIR}"
            FILES_MATCHING PATTERN "*.traineddata")
  endif()
endfunction()

# Install compiled translations into share/visipilot/translations/.
#
# @param source_dir Directory that contains *.qm; ignored when absent.
function(visipilot_install_translations source_dir)
  if(EXISTS "${source_dir}")
    install(DIRECTORY "${source_dir}/"
            DESTINATION "${VISIPILOT_INSTALL_TRANSLATIONS_DIR}"
            FILES_MATCHING PATTERN "*.qm")
  endif()
endfunction()

# Third-party runtimes (Qt plugins, OpenCV/Tesseract DLLs) are collected by
# windeployqt and the vcpkg app-local deployment pass in Step 20. This helper is
# the documented hook so packaging never invents a second layout.
function(visipilot_install_runtime_dependencies)
  # TODO(step-20): run windeployqt and copy vcpkg app-local DLLs next to bin/.
endfunction()
