cmake_minimum_required(VERSION 3.22)
project(tpdf VERSION 0.1.1 LANGUAGES C)
include(CTest)
include(GNUInstallDirs)
find_path(TCL_INCLUDE_PATH tcl.h PATH_SUFFIXES tcl9.1 tcl REQUIRED)
find_library(TCL_STUB_LIBRARY NAMES tclstub9.1 tclstub91 tclstub HINTS "${TCL_LIBRARY_DIR}" REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PDFIO REQUIRED IMPORTED_TARGET pdfio>=1.6.7)
find_path(CMARK_INCLUDE_DIR cmark-gfm.h REQUIRED)
find_library(CMARK_LIBRARY cmark-gfm REQUIRED)

find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
set(font_files
    fonts/LiberationSans-Regular.ttf
    fonts/LiberationSans-Bold.ttf
    fonts/LiberationSans-Italic.ttf
    fonts/LiberationSans-BoldItalic.ttf
    fonts/LiberationMono-Regular.ttf)
list(TRANSFORM font_files PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
add_custom_command(OUTPUT fonts.inc encodings.inc
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tools/tables.py" ${font_files}
    DEPENDS tools/tables.py ${font_files} VERBATIM)
add_library(tpdf MODULE
    fonts.inc encodings.inc
    src/tpdf.c src/pdfguard.c src/lex.c src/fonts.c src/extract.c
    src/layout.c src/markdown.c)
target_compile_features(tpdf PRIVATE c_std_11)
target_compile_definitions(tpdf PRIVATE USE_TCL_STUBS TPDF_VERSION="${PROJECT_VERSION}")
target_include_directories(tpdf PRIVATE "${TCL_INCLUDE_PATH}" "${CMARK_INCLUDE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(tpdf PRIVATE "${TCL_STUB_LIBRARY}" PkgConfig::PDFIO "${CMARK_LIBRARY}" m)
set_target_properties(tpdf PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
if(APPLE)
    set_target_properties(tpdf PROPERTIES INSTALL_RPATH "@loader_path/..")
elseif(UNIX)
    set_target_properties(tpdf PROPERTIES INSTALL_RPATH "$ORIGIN/..")
endif()
target_compile_options(tpdf PRIVATE -Wall -Wextra -Wpedantic)
set(package_dir "${CMAKE_INSTALL_LIBDIR}/tpdf${PROJECT_VERSION}")
configure_file(pkgIndex.tcl.in pkgIndex.tcl @ONLY)
configure_file(library/safe.tcl safe.tcl COPYONLY)
configure_file(library/worker.tcl worker.tcl COPYONLY)
install(TARGETS tpdf LIBRARY DESTINATION "${package_dir}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/pkgIndex.tcl" README.md
    library/safe.tcl library/worker.tcl
    LICENSE CMARK-GFM-LICENSE.txt fonts/OFL.txt DESTINATION "${package_dir}")
if(BUILD_TESTING)
    find_program(TCL_TCLSH NAMES tclsh9.1 REQUIRED)
    add_test(NAME tpdf COMMAND "${TCL_TCLSH}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/pdf.test"
        "$<TARGET_FILE:tpdf>" "${Python3_EXECUTABLE}")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|aarch64)$")
        add_test(NAME tpdf-safe COMMAND "${TCL_TCLSH}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/safe.test"
            "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endif()
