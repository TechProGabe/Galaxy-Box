# Galaxy-Box: builds default.xbe with RXDK's clang. Run it through tools/build.py, which passes the pinned tools.
#
# Adding a file: put it anywhere under src/ and build. Nothing here changes. The exceptions are
#   src/host/              only in the host build (cmake/host.cmake, H01)
#   *.nolto.c, *.nolto.cpp and src/hw/string.c    built without LTO, see GXB_NO_LTO below
#
# Files other cards add; each is used as soon as it exists:
#   cmake/opt.cmake      O02  optimization flags, on the targets gxb_abi (everything) and gxb_port (src/ only)
#   cmake/petari.cmake   D05  the game: make an OBJECT library that links gxb_abi, then
#                             target_link_libraries(galaxybox PRIVATE <it>)
#   cmake/host.cmake     H01  the Linux build, chosen with -DGXB_HOST=ON and no toolchain file
cmake_minimum_required(VERSION 3.28)
project(GalaxyBox VERSION 0.1.0 LANGUAGES C CXX)

# The one place our title ID is defined. "GX" 0001: no retail title uses the publisher code GX (0x4758).
# It names the folder for saves and logs, so it can never change once people have saves.
set(GXB_TITLE_ID 47580001)
# The main thread's stack, committed whole: system.stack_main in port/ledger.toml. Without this it would be 4 KB.
set(GXB_MAIN_STACK 262144)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
option(GXB_HOST "Build the host version instead of an XBE" OFF)

file(GLOB_RECURSE GXB_SOURCES RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS src/*.c src/*.cpp)
list(FILTER GXB_SOURCES EXCLUDE REGEX "^src/host/")

if(GXB_HOST)
  include(cmake/host.cmake)
  return()
endif()
if(NOT GXB_SDK)
  message(FATAL_ERROR "Build with: python3 tools/build.py")
endif()
include(cmake/xbe.cmake)

# --- flags -----------------------------------------------------------------------------------------
# Never add -ffreestanding or -fno-builtin: they turn every sqrtf, fabsf and small copy into a call.

# Needed by everything that ends up in the XBE, the game included.
add_library(gxb_abi INTERFACE)
target_compile_options(gxb_abi INTERFACE
  -mlong-double-64 -fms-extensions -fms-compatibility -femulated-tls
  -fno-exceptions -fdwarf-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables
  # Statics inside functions get no lock, as on the Wii; the lock's code is in the library we don't link.
  $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>
  -fno-stack-protector -fno-math-errno -ffunction-sections -fdata-sections
  $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti> $<$<COMPILE_LANGUAGE:CXX>:-fcheck-new>
  "SHELL:-include picolibc.h"
  "-ffile-prefix-map=${CMAKE_SOURCE_DIR}/=")  # no local paths in the XBE
target_compile_definitions(gxb_abi INTERFACE _XBOX XBOX GXB_TITLE_ID=0x${GXB_TITLE_ID}u GXB_TITLE_ID_TEXT="${GXB_TITLE_ID}"
  GXB_DEBUG=$<CONFIG:Debug>)
target_include_directories(gxb_abi SYSTEM INTERFACE ${GXB_SDK}/include ${GXB_CLANG_LIB}/include)

# Only for our own code in src/.
add_library(gxb_port INTERFACE)
target_link_libraries(gxb_port INTERFACE gxb_abi)
target_compile_options(gxb_port INTERFACE -Wall -Wextra
  $<$<COMPILE_LANGUAGE:CXX>:-std=c++17> $<$<COMPILE_LANGUAGE:C>:-std=gnu11>)
target_include_directories(gxb_port INTERFACE include src ${CMAKE_BINARY_DIR}/generated)

set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_C_FLAGS_DEBUG "-O1 -fno-omit-frame-pointer")
set(CMAKE_CXX_FLAGS_DEBUG "-O1 -fno-omit-frame-pointer")
set(GXB_LTO $<$<CONFIG:Release>:-flto=thin>)

# --- program ---------------------------------------------------------------------------------------
# The compiler calls memcpy, memset and friends by itself, after LTO has already dropped what looked unused.
# So files that define them are built without LTO.
set(GXB_NO_LTO ${GXB_SOURCES})
list(FILTER GXB_NO_LTO INCLUDE REGEX "^src/hw/string\\.c$|\\.nolto\\.(c|cpp)$")
set(GXB_WITH_LTO ${GXB_SOURCES})
list(REMOVE_ITEM GXB_WITH_LTO ${GXB_NO_LTO} "")

add_library(gxb_nolto OBJECT ${GXB_NO_LTO} cmake/cxxabi.cpp)
target_link_libraries(gxb_nolto PRIVATE gxb_port)

add_executable(galaxybox ${GXB_WITH_LTO})
target_compile_options(galaxybox PRIVATE ${GXB_LTO})
target_link_options(galaxybox PRIVATE ${GXB_LTO})
target_link_libraries(galaxybox PRIVATE gxb_port gxb_nolto)

# Commit and build kind for the log and the loading screen; the header changes only when they do.
add_custom_target(gxb_build_id
  COMMAND ${CMAKE_COMMAND} -DSOURCE=${CMAKE_SOURCE_DIR} -DVERSION=${PROJECT_VERSION} -DKIND=$<LOWER_CASE:$<CONFIG>>
          -DOUT=${CMAKE_BINARY_DIR}/generated/gxb_build_id.h -P ${CMAKE_SOURCE_DIR}/cmake/build_id.cmake
  BYPRODUCTS ${CMAKE_BINARY_DIR}/generated/gxb_build_id.h
  COMMENT "Checking the build ID" VERBATIM)
add_dependencies(galaxybox gxb_build_id)

include(cmake/opt.cmake OPTIONAL)
include(cmake/petari.cmake OPTIONAL)

gxb_link_xbe(galaxybox NAME "Galaxy-Box" TITLE_ID ${GXB_TITLE_ID} STACK ${GXB_MAIN_STACK})
