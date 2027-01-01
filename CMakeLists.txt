cmake_minimum_required(VERSION 3.20)
project(GrafeqReborn VERSION 1.0.8 LANGUAGES C CXX)
enable_language(RC)

find_package(Git QUIET)
set(GQ_SOURCE_REVISION "unknown")
if(GIT_FOUND)
  execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE _gq_revision OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET RESULT_VARIABLE _gq_revision_result)
  if(_gq_revision_result EQUAL 0)
    set(GQ_SOURCE_REVISION "${_gq_revision}")
    execute_process(COMMAND "${GIT_EXECUTABLE}" diff-index --quiet HEAD --
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      RESULT_VARIABLE _gq_dirty)
    if(NOT _gq_dirty EQUAL 0)
      string(APPEND GQ_SOURCE_REVISION "-dirty")
    endif()
  endif()
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(GQ_SINGLE_FILE "Embed the FLINT runtime inside the executables" ON)
# Default: the embedded-DLL build, which is what tools/bootstrap_flint.sh
# provisions and what the published release uses.  The fully static build
# needs a separately built third_party/flint-static/lib/libflint.a and must be
# requested explicitly with -DGQ_FLINT_STATIC=ON.
option(GQ_FLINT_STATIC "Link FLINT from third_party/flint-static/lib/libflint.a" OFF)
set(GQ_FLINT_STATIC_LIB
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/flint-static/lib/libflint.a")

if(DEFINED ENV{MSYS2_ROOT} AND NOT "$ENV{MSYS2_ROOT}" STREQUAL "")
  file(TO_CMAKE_PATH "$ENV{MSYS2_ROOT}/ucrt64" _gq_default_ucrt)
else()
  set(_gq_default_ucrt "C:/msys64/ucrt64")
endif()
set(MSYS_UCRT "${_gq_default_ucrt}" CACHE PATH
    "MSYS2 UCRT64 toolchain prefix (headers, import libraries, static archives)")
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
  "${FLINT_LOCAL}/bin/libgcc_s_seh-1.dll"
  "${GQ_STUB_DLL}"
)

if(NOT GQ_FLINT_STATIC)
  foreach(_dll IN LISTS GQ_RUNTIME_DLLS)
    if(NOT _dll STREQUAL "${GQ_STUB_DLL}" AND NOT EXISTS "${_dll}")
      message(FATAL_ERROR
        "Runtime DLL not found: ${_dll}\n"
        "Run tools/bootstrap_flint.sh (see third_party/README.md), or pass\n"
        "-DFLINT_LOCAL=<prefix> pointing at a complete FLINT/Arb install.")
    endif()
  endforeach()
endif()

set(GQ_CORE_SOURCES
  core/parser.cpp
  core/eval.cpp
  core/eval_fast.cpp
  core/rays.cpp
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
if(GQ_FLINT_STATIC)
  set(GQ_LAYOUT "static")
elseif(GQ_SINGLE_FILE)
  set(GQ_LAYOUT "embedded")
else()
  set(GQ_LAYOUT "side-by-side")
endif()
file(RELATIVE_PATH GQ_PAYLOAD_REL "${CMAKE_CURRENT_SOURCE_DIR}" "${GQ_PAYLOAD_BIN}")
file(RELATIVE_PATH GQ_STUB_DIR_REL "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/stub")
set(GQ_BUILD_INFO "${CMAKE_CURRENT_BINARY_DIR}/BUILD-INFO.txt")
set(_gq_build_info
  "GrafeqReborn ${PROJECT_VERSION}\nlayout: ${GQ_LAYOUT}\nbuild-type: ${CMAKE_BUILD_TYPE}\ncompiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\ngenerator: ${CMAKE_GENERATOR}\nsource: ${GQ_SOURCE_REVISION}\n")
if(GQ_LAYOUT STREQUAL "embedded")
  string(APPEND _gq_build_info
    "payload: ${GQ_PAYLOAD_REL}\nstub-dir: ${GQ_STUB_DIR_REL}\n")
endif()
if(GQ_LAYOUT STREQUAL "side-by-side" OR GQ_LAYOUT STREQUAL "embedded")
  string(APPEND _gq_build_info "runtime-dlls:\n")
  foreach(_dll IN LISTS GQ_RUNTIME_DLLS)
    get_filename_component(_dll_name "${_dll}" NAME)
    string(APPEND _gq_build_info "  ${_dll_name}\n")
  endforeach()
endif()
file(WRITE "${GQ_BUILD_INFO}" "${_gq_build_info}")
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
if(GQ_SINGLE_FILE AND NOT GQ_FLINT_STATIC AND (NOT GQ_GENDEF OR NOT GQ_DLLTOOL))
  message(FATAL_ERROR
    "GQ_SINGLE_FILE=ON needs both gendef and dlltool to build the delay-load\n"
    "import library for libflint-24.dll, but they were not found under\n"
    "${MSYS_UCRT}/bin.  Install the MSYS2 mingw-w64-ucrt-x86_64-tools package,\n"
    "pass -DGQ_GENDEF=<path> -DGQ_DLLTOOL=<path>, or configure with\n"
    "-DGQ_SINGLE_FILE=OFF for the side-by-side DLL layout.")
endif()
if(GQ_SINGLE_FILE AND NOT GQ_FLINT_STATIC)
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
    target_link_options(${target} PRIVATE -static-libgcc -static-libstdc++)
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
  native/app_state.cpp
  native/app_state.h
  native/render_jobs.cpp
  native/documents.cpp
  native/dialogs.cpp
  native/main_window.cpp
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
    "${GQ_BUILD_INFO}"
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

  add_executable(test_fastdiff tests/test_fastdiff.cpp)
  target_compile_options(test_fastdiff PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  target_link_libraries(test_fastdiff PRIVATE gqcore)
  gq_embed_runtime(test_fastdiff)
  add_test(NAME fastdiff COMMAND $<TARGET_FILE:test_fastdiff>)

  add_executable(test_rays tests/test_rays.cpp)
  target_compile_options(test_rays PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  target_link_libraries(test_rays PRIVATE gqcore)
  gq_embed_runtime(test_rays)
  add_test(NAME rays COMMAND $<TARGET_FILE:test_rays>)

  add_executable(test_progressive tests/test_progressive.cpp)
  target_compile_options(test_progressive PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  target_link_libraries(test_progressive PRIVATE gqcore)
  gq_embed_runtime(test_progressive)
  add_test(NAME progressive COMMAND $<TARGET_FILE:test_progressive>)

  add_executable(test_frame_queue tests/test_frame_queue.cpp)
  target_include_directories(test_frame_queue PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/native")
  target_compile_options(test_frame_queue PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  add_test(NAME frame_queue COMMAND $<TARGET_FILE:test_frame_queue>)

  add_executable(test_mini_json tests/test_mini_json.cpp)
  target_include_directories(test_mini_json PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/native")
  target_compile_options(test_mini_json PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  add_test(NAME mini_json COMMAND $<TARGET_FILE:test_mini_json>)

  add_executable(test_parallel tests/test_parallel.cpp)
  target_compile_options(test_parallel PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  target_link_libraries(test_parallel PRIVATE gqcore)
  gq_embed_runtime(test_parallel)
  add_test(NAME parallel COMMAND $<TARGET_FILE:test_parallel>)

  add_executable(test_seed tests/test_seed.cpp)
  target_compile_options(test_seed PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  target_link_libraries(test_seed PRIVATE gqcore)
  gq_embed_runtime(test_seed)
  add_test(NAME seed COMMAND $<TARGET_FILE:test_seed>)

  add_executable(test_parse_binding tests/test_parse_binding.cpp)
  target_compile_options(test_parse_binding PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
  target_link_libraries(test_parse_binding PRIVATE gqcore)
  gq_embed_runtime(test_parse_binding)
  add_test(NAME parse_binding COMMAND $<TARGET_FILE:test_parse_binding>)

  set(GQ_CLI_TESTS
    check_syntax
    check_multiinv
    check_inverse_diamond
    check_rational_gcd
    check_soundness
    check_png_meta
    check_parametric
  )
  foreach(t IN LISTS GQ_CLI_TESTS)
    add_test(NAME ${t}
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/${t}.py
                     $<TARGET_FILE:gqcli>)
  endforeach()
  add_test(NAME check_binding
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_binding.py
                   $<TARGET_FILE:gqcli> $<TARGET_FILE:GrafeqReborn>)
  # Scripts that drive the GUI executable headlessly: each one takes the
  # executable path as its only argument.
  set(GQ_GUI_TESTS
    check_polar
    check_gqs
    check_json
    check_export_errors
    check_export_alpha
  )
  foreach(t IN LISTS GQ_GUI_TESTS)
    add_test(NAME ${t}
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/${t}.py
                     $<TARGET_FILE:GrafeqReborn>)
  endforeach()
  if(GQ_FLINT_STATIC)
    add_test(NAME check_runtime
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_runtime.py
                     --static $<TARGET_FILE:GrafeqReborn> $<TARGET_FILE:gqcli>)
  elseif(GQ_SINGLE_FILE)
    add_test(NAME check_runtime
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_runtime.py
                     --payload ${GQ_PAYLOAD_BIN}
                     --search ${CMAKE_BINARY_DIR}/stub
                     --search ${FLINT_LOCAL}/bin
                     $<TARGET_FILE:GrafeqReborn> $<TARGET_FILE:gqcli>)
  else()
    add_test(NAME check_runtime
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_runtime.py
                     --dir $<TARGET_FILE_DIR:gqcli>
                     $<TARGET_FILE:GrafeqReborn> $<TARGET_FILE:gqcli>)
  endif()
endif()
