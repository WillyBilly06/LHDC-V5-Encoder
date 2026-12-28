# LHDC V5 encoder - portable C port
#
# Works both as a plain CMake project/subdirectory and as an ESP-IDF component
# (drop this directory into your project's `components/` folder).

set(LHDCV5_SOURCES
    src/lhdcv5_api.c
    src/lhdcv5_frame.c
    src/lhdcv5_kernels.c
    src/lhdcv5_tables.c
    src/lhdcv5_transform.c)

if(ESP_PLATFORM)
  idf_component_register(
    SRCS ${LHDCV5_SOURCES} src/lhdcv5_kernels_lx6.S
    INCLUDE_DIRS include
    PRIV_INCLUDE_DIRS src)
  # One optimization level in every project. -ffp-contract=off: the rate control needs one rounding per operation, otherwise the
  # streams differ from the reference encoder.
  target_compile_options(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:C>:-O2 -ffp-contract=off -fno-math-errno>)
  # A lower limit saves RAM (see README), for example:
  # target_compile_definitions(${COMPONENT_LIB} PRIVATE LHDCV5_MAX_SAMPLE_RATE=96000)
  return()
endif()

cmake_minimum_required(VERSION 3.13)
project(lhdcv5_enc C)

add_library(lhdcv5_enc STATIC ${LHDCV5_SOURCES})
target_include_directories(lhdcv5_enc PUBLIC include PRIVATE src)
if(NOT MSVC)
  target_compile_options(lhdcv5_enc PRIVATE -ffp-contract=off)
endif()
set_property(TARGET lhdcv5_enc PROPERTY C_STANDARD 99)

# Optional RAM cap: cmake -DLHDCV5_MAX_SAMPLE_RATE=48000 ...
if(DEFINED LHDCV5_MAX_SAMPLE_RATE)
  target_compile_definitions(lhdcv5_enc PRIVATE
      LHDCV5_MAX_SAMPLE_RATE=${LHDCV5_MAX_SAMPLE_RATE})
endif()

option(LHDCV5_BUILD_TESTS "Build test harness" OFF)
if(LHDCV5_BUILD_TESTS)
  add_executable(ref_encode_c test/ref_encode_c.c)
  target_link_libraries(ref_encode_c lhdcv5_enc)
endif()

option(LHDCV5_BUILD_EXAMPLES "Build examples" OFF)
if(LHDCV5_BUILD_EXAMPLES)
  add_executable(encode_stdin examples/encode_stdin.c)
  target_link_libraries(encode_stdin lhdcv5_enc)
endif()
