cmake_minimum_required(VERSION 3.20)
project(GrafeqReborn VERSION 1.0.0 LANGUAGES C CXX)
enable_language(RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(GQ_SINGLE_FILE "Embed the FLINT runtime inside the executables" ON)
# Default: link the static FLINT when third_party/flint-static holds one.
# GQ_FLINT_STATIC=OFF selects the embedded-DLL build instead; both choices are
# explicit so the produced binary shape does not depend on which files happen
# to exist on the build machine.
option(GQ_FLINT_STATIC "Link FLINT from third_party/flint-static/lib/libflint.a" ON)
set(GQ_FLINT_STATIC_LIB
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/flint-static/lib/libflint.a")

set(MSYS_UCRT "C:/msys64/ucrt64")
set(FLINT_LOCAL "${CMAKE_CURRENT_SOURCE_DIR}/third_party/flint-ucrt64"
    CACHE PATH "FLINT/Arb prefix (include/, lib/, bin/)")
list(PREPEND CMAKE_PREFIX_PATH "${MSYS_UCRT}")

# Fail at configure time with an actionable message instead of a link error
# deep in the build.  tools/bootstrap_flint.sh fetches the pinned packages.
if(NOT EXISTS "${FLINT_LOCAL}/include/flint/flint.h")
  message(FATAL_ERROR
    "FLINT/Arb headers not found under ${FLINT_LOCAL}.\n"
    "Run tools/bootstrap_flint.sh on MSYS2 (see third_party/README.md), or\n"
    "pass -DFLINT_LOCAL=<prefix> pointing at an existing FLINT install.")
endif()
if(GQ_FLINT_STATIC AND NOT EXISTS "${GQ_FLINT_STATIC_LIB}")
  message(FATAL_ERROR
    "GQ_FLINT_STATIC=ON but ${GQ_FLINT_STATIC_LIB} is missing.\n"
    "Build the static FLINT (see third_party/README.md) or configure with\n"
    "-DGQ_FLINT_STATIC=OFF to use the embedded-DLL build.")
endif()

include_directories(
  ${CMAKE_CURRENT_SOURCE_DIR}/core
  ${CMAKE_CURRENT_SOURCE_DIR}/native
  ${FLINT_LOCAL}/include
  ${MSYS_UCRT}/include
)
link_directories(${FLINT_LOCAL}/lib ${MSYS_UCRT}/lib)

# --------------------------------------------------------------------------
# BLAS stand-in
#
# libflint-24.dll imports cblas_dgemm and cblas_sgemm from OpenBLAS, but this
# project evaluates scalars only (arb/fmpz/fmpq) and never touches FLINT
# matrices or FFTs.  Shipping a 44 MB OpenBLAS plus its gfortran, quadmath and
# gomp companions for two unreachable functions is wasteful, so a stub with
# exactly those exports satisfies the loader and aborts loudly if it is ever
# reached.  The test suites confirm the results are unchanged.
set(GQ_STUB_DLL "${CMAKE_BINARY_DIR}/stub/libopenblas.dll")
add_custom_command(
  OUTPUT "${GQ_STUB_DLL}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/stub"
  COMMAND ${CMAKE_C_COMPILER} -O2 -shared -o "${GQ_STUB_DLL}"
          "${CMAKE_CURRENT_SOURCE_DIR}/tools/blas_stub.c"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/blas_stub.c"
  VERBATIM)
add_custom_target(blas_stub DEPENDS "${GQ_STUB_DLL}")

# Runtime files needed beside the executables in the side-by-side layout.
set(GQ_RUNTIME_DLLS
  "${FLINT_LOCAL}/bin/libflint-24.dll"
  "${FLINT_LOCAL}/bin/libgmp-10.dll"
  "${FLINT_LOCAL}/bin/libmpfr-6.dll"
  "${FLINT_LOCAL}/bin/zlib1.dll"
  "${FLINT_LOCAL}/bin/libwinpthread-1.dll"
  "${GQ_STUB_DLL}"
)

set(GQ_CORE_SOURCES
  core/parser.cpp
  core/eval.cpp
  core/eval_fast.cpp
  core/render.cpp
  core/gq_c.cpp
  core/png_writer.cpp
  core/gpu_preview.cpp
  native/payload.cpp
)

add_library(gqcore STATIC ${GQ_CORE_SOURCES})
target_compile_options(gqcore PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
# libflint is linked by each executable rather than here, so the GUI can use a
# delay-loaded import library instead of the plain one.
target_link_libraries(gqcore PUBLIC d3d11 d3dcompiler dxgi)

# --------------------------------------------------------------------------
# Single-file payload: the DLLs, deflated, as one resource.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(GQ_PAYLOAD_BIN "${CMAKE_BINARY_DIR}/payload.bin")
add_custom_command(
  OUTPUT "${GQ_PAYLOAD_BIN}"
  COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/make_payload.py"
          "${GQ_PAYLOAD_BIN}" ${GQ_RUNTIME_DLLS}
  DEPENDS ${GQ_RUNTIME_DLLS} "${CMAKE_CURRENT_SOURCE_DIR}/tools/make_payload.py"
  VERBATIM)
set(GQ_PAYLOAD_RC "${CMAKE_BINARY_DIR}/payload.rc")
# The id is spelled out because an undefined name in a resource script becomes a
# *named* resource instead of a numeric one.
file(WRITE "${GQ_PAYLOAD_RC}"
  "#define IDR_PAYLOAD 102\nIDR_PAYLOAD RCDATA \"payload.bin\"\n")

# Delay-load import library for libflint-24.dll: the loader must not resolve it
# until payload::prepare() has unpacked it into the per-user cache.
set(GQ_FLINT_DELAYLIB "${CMAKE_BINARY_DIR}/libflint_delay.a")
find_program(GQ_GENDEF gendef HINTS "${MSYS_UCRT}/bin")
find_program(GQ_DLLTOOL dlltool HINTS "${MSYS_UCRT}/bin")
if(GQ_SINGLE_FILE AND GQ_GENDEF AND GQ_DLLTOOL)
  set(GQ_FLINT_DEF "${CMAKE_BINARY_DIR}/libflint-24.def")
  add_custom_command(
    OUTPUT "${GQ_FLINT_DELAYLIB}"
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_delaylib.py"
            "${GQ_GENDEF}" "${GQ_DLLTOOL}" "${FLINT_LOCAL}/bin/libflint-24.dll"
            "${GQ_FLINT_DEF}" "${GQ_FLINT_DELAYLIB}"
    DEPENDS "${FLINT_LOCAL}/bin/libflint-24.dll"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_delaylib.py"
    VERBATIM)
  add_custom_target(flint_delay DEPENDS "${GQ_FLINT_DELAYLIB}")
else()
  set(GQ_SINGLE_FILE OFF)
endif()

# Gives an executable everything it needs to run with nothing beside it: the
# delay-loaded FLINT import library, the payload resource holding the DLLs, and
# static archives for zlib and the C++ runtime.  GMP, MPFR and FLINT stay
# dynamic because libflint-24.dll imports the GMP and MPFR DLLs itself, so a
# second static copy inside the process would mean two instances of the same
# library.
function(gq_embed_runtime target)
  if(GQ_FLINT_STATIC)
    # Fully static: no payload, no delay load, no cache directory.  FLINT was
    # built with --disable-shared -ffunction-sections -fdata-sections, so
    # --gc-sections can drop every function this program never reaches; -s
    # drops the symbol table.  GMP, MPFR, zlib and winpthread must be static
    # archives too.
    target_link_options(${target} PRIVATE -static -Wl,--gc-sections -s)
    target_link_libraries(${target} PRIVATE
      # Static archives resolve in one pass, so MPFR must precede GMP and GMP
      # is repeated for the symbols MPFR pulls in.
      "${GQ_FLINT_STATIC_LIB}"
      "${MSYS_UCRT}/lib/libmpfr.a" "${MSYS_UCRT}/lib/libgmp.a"
      "${MSYS_UCRT}/lib/libmpfr.a" "${MSYS_UCRT}/lib/libgmp.a"
      "${MSYS_UCRT}/lib/libz.a" "${MSYS_UCRT}/lib/libwinpthread.a")
    return()
  endif()
  if(NOT GQ_SINGLE_FILE)
    target_link_libraries(${target} PRIVATE flint)
    return()
  endif()
  add_dependencies(${target} flint_delay blas_stub)
  target_sources(${target} PRIVATE "${GQ_PAYLOAD_RC}")
  set_source_files_properties("${GQ_PAYLOAD_RC}" PROPERTIES
    OBJECT_DEPENDS "${GQ_PAYLOAD_BIN}")
  target_include_directories(${target} PRIVATE "${CMAKE_BINARY_DIR}")
  target_link_options(${target} PRIVATE -static)
  target_link_libraries(${target} PRIVATE
    "${GQ_FLINT_DELAYLIB}" -ldelayimp
    "${MSYS_UCRT}/lib/libgmp.dll.a" "${MSYS_UCRT}/lib/libmpfr.dll.a"
    "${MSYS_UCRT}/lib/libz.a" "${MSYS_UCRT}/lib/libwinpthread.a")
endfunction()

# --------------------------------------------------------------------------
# Command-line front end.  It no longer depends on any GUI toolkit.
add_executable(gqcli core/cli.cpp native/app.rc)
target_compile_options(gqcli PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
target_link_options(gqcli PRIVATE -municode)
target_link_libraries(gqcli PRIVATE gqcore)
gq_embed_runtime(gqcli)

# --------------------------------------------------------------------------
# Native Win32/GDI front end: no Qt, no external UI framework.
add_executable(GrafeqReborn WIN32
  native/main.cpp
  native/ui_theme.cpp
  native/ui_theme.h
  native/graph_canvas.cpp
  native/graph_canvas.h
  native/polar_scope.cpp
  native/polar_scope.h
  native/relation_utils.cpp
  native/relation_utils.h
  native/gqs_import.cpp
  native/gqs_import.h
  native/gqs_export.cpp
  native/gqs_export.h
  native/payload.h
  native/mini_json.h
  native/app_model.h
  native/examples.hpp
  native/app.rc
)
target_compile_options(GrafeqReborn PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
target_link_options(GrafeqReborn PRIVATE -municode)
target_link_libraries(GrafeqReborn PRIVATE
  gqcore
  gdi32 comctl32 comdlg32 shell32 ole32 user32 advapi32 msimg32
)
gq_embed_runtime(GrafeqReborn)

# Side-by-side builds keep the runtime DLLs next to the executables.
if(NOT GQ_SINGLE_FILE AND NOT GQ_FLINT_STATIC)
  foreach(target gqcli GrafeqReborn)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${GQ_RUNTIME_DLLS}
        "$<TARGET_FILE_DIR:${target}>"
      VERBATIM)
  endforeach()
endif()

# Clean release folder at the repository root: the executables, and in the
# side-by-side layout also their runtime DLLs.  `build/` and `release/` are
# gitignored.
set(RELEASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/release")
add_custom_target(dist
  COMMAND ${CMAKE_COMMAND} -E make_directory "${RELEASE_DIR}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "$<TARGET_FILE:GrafeqReborn>" "$<TARGET_FILE:gqcli>"
    "${RELEASE_DIR}"
  DEPENDS GrafeqReborn gqcli
  VERBATIM
)
if(NOT GQ_SINGLE_FILE AND NOT GQ_FLINT_STATIC)
  add_custom_command(TARGET dist POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${GQ_RUNTIME_DLLS} "${RELEASE_DIR}"
    VERBATIM)
endif()
# --------------------------------------------------------------------------
# Regression tests (ctest).  The Python checks exercise the shipped binaries
# end to end; the ABI test is compiled against the public C header and links
# the same core library as the applications.
include(CTest)
if(BUILD_TESTING)
  add_executable(test_abi tests/test_abi.c)
  target_compile_options(test_abi PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  target_link_libraries(test_abi PRIVATE gqcore)
  gq_embed_runtime(test_abi)
  add_test(NAME abi COMMAND $<TARGET_FILE:test_abi>)

  add_executable(test_polar_zoom tests/test_polar_zoom.cpp native/polar_scope.cpp)
  target_include_directories(test_polar_zoom PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/native")
  target_compile_options(test_polar_zoom PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  add_test(NAME polar_zoom COMMAND $<TARGET_FILE:test_polar_zoom>)

  set(GQ_CLI_TESTS
    check_syntax
    check_multiinv
    check_inverse_diamond
    check_rational_gcd
    check_soundness
  )
  foreach(t IN LISTS GQ_CLI_TESTS)
    add_test(NAME ${t}
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/${t}.py
                     $<TARGET_FILE:gqcli>)
  endforeach()
  add_test(NAME check_binding
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_binding.py
                   $<TARGET_FILE:gqcli> $<TARGET_FILE:GrafeqReborn>)
  add_test(NAME check_polar
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_polar.py
                   $<TARGET_FILE:GrafeqReborn>)
  add_test(NAME check_gqs
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_gqs.py
                   $<TARGET_FILE:GrafeqReborn>)
endif()
