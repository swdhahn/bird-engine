# libsodium, compiled from the pinned release archive into one static target.
#
# Upstream ships autotools, Visual Studio, and Zig builds but no CMake build.
# One target here serves every platform the engine supports, with identical
# versions and settings. SIMD variants are selected at run time by libsodium.
include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(bird_sodium
    URL https://download.libsodium.org/libsodium/releases/libsodium-1.0.23.tar.gz
        https://github.com/jedisct1/libsodium/releases/download/1.0.23-RELEASE/libsodium-1.0.23.tar.gz
    URL_HASH SHA256=7a43b97568d3a6b6dbfe1ccef8f13a7a0a04d8ec06499c0353014d5bfe47adf4)
FetchContent_MakeAvailable(bird_sodium)

set(_sodium_root ${bird_sodium_SOURCE_DIR}/src/libsodium)
set(_sodium_generated ${CMAKE_CURRENT_BINARY_DIR}/sodium-generated)
# The archive carries the resolved version header only for Visual Studio.
configure_file(${bird_sodium_SOURCE_DIR}/builds/msvc/version.h
               ${_sodium_generated}/sodium/version.h COPYONLY)
# version.h includes its sibling by a relative path.
configure_file(${_sodium_root}/include/sodium/export.h
               ${_sodium_generated}/sodium/export.h COPYONLY)

file(GLOB_RECURSE _sodium_sources CONFIGURE_DEPENDS ${_sodium_root}/*.c)
add_library(bird_sodium STATIC ${_sodium_sources})
target_include_directories(bird_sodium
    SYSTEM PUBLIC ${_sodium_root}/include ${_sodium_generated}
    PRIVATE ${_sodium_root}/include/sodium ${_sodium_generated}/sodium)
target_compile_definitions(bird_sodium
    PUBLIC SODIUM_STATIC
    PRIVATE CONFIGURED=1)
# Hidden, so a game that links its own libsodium never binds to this copy.
set_target_properties(bird_sodium PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)

include(TestBigEndian)
test_big_endian(_sodium_big_endian)
if(NOT _sodium_big_endian)
  target_compile_definitions(bird_sodium PRIVATE NATIVE_LITTLE_ENDIAN=1)
endif()

if(MSVC)
  target_compile_definitions(bird_sodium PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(bird_sodium PRIVATE /w)
else()
  target_compile_options(bird_sodium PRIVATE -w -fno-strict-aliasing)
  # Unoptimised cryptography is an order of magnitude slower, enough to stall a
  # debug build; nobody debugs into this target.
  target_compile_options(bird_sodium PRIVATE $<$<CONFIG:Debug>:-O2>)
  target_compile_definitions(bird_sodium PRIVATE
      HAVE_INLINE_ASM=1 HAVE_C_VARARRAYS=1 HAVE_GCC_MEMORY_FENCES=1)
  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_compile_definitions(bird_sodium PRIVATE HAVE_TI_MODE=1)
  endif()
  if(UNIX AND NOT EMSCRIPTEN)
    target_compile_definitions(bird_sodium PRIVATE
        HAVE_WEAK_SYMBOLS=1 HAVE_PTHREAD=1 HAVE_SYS_MMAN_H=1 HAVE_MMAP=1
        HAVE_MPROTECT=1 HAVE_MLOCK=1 HAVE_MADVISE=1 HAVE_POSIX_MEMALIGN=1
        HAVE_GETPID=1 HAVE_NANOSLEEP=1 HAVE_RAISE=1 HAVE_SYSCONF=1)
  endif()
  if(APPLE)
    target_compile_definitions(bird_sodium PRIVATE HAVE_SAFE_ARC4RANDOM=1)
  endif()
  # Universal Apple binaries share one flag set between architectures, so they
  # use the portable code.
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND NOT EMSCRIPTEN
     AND NOT CMAKE_OSX_ARCHITECTURES)
    target_compile_definitions(bird_sodium PRIVATE
        HAVE_CPUID=1 HAVE_MMINTRIN_H=1 HAVE_EMMINTRIN_H=1 HAVE_PMMINTRIN_H=1
        HAVE_TMMINTRIN_H=1 HAVE_SMMINTRIN_H=1 HAVE_AVXINTRIN_H=1
        HAVE_AVX2INTRIN_H=1 HAVE_WMMINTRIN_H=1)
  endif()
endif()
