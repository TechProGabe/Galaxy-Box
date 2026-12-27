# Galaxy-Box: builds default.xbe with RXDK's clang. Run it through tools/build.py, which passes the pinned tools.
#
# Adding a file: put it anywhere under src/ and build. Nothing here changes. The exceptions are
#   src/host/              only in the host build (cmake/host.cmake, H01)
#   src/sdk/               the Wii SDK's functions: built like the game, with Petari's headers (cmake/petari.cmake)
#   *.nolto.c, *.nolto.cpp and src/hw/string.c    built without LTO, see GXB_NO_LTO below
#
# Files other cards add; each is used as soon as it exists:
#   cmake/opt.cmake      O02  optimization flags, on the targets gxb_abi (everything) and gxb_port (src/ only)
#   cmake/host.cmake     H01  the Linux build, chosen with -DGXB_HOST=ON and no toolchain file
# The game itself comes from third_party/petari, with its own flags: cmake/petari.cmake.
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
# Read from the environment on every run, never kept, so a normal build can't start the game by accident:
#   GXB_START_GAME=1 python3 tools/build.py
set(GXB_START_GAME 0)
if("$ENV{GXB_START_GAME}")
  set(GXB_START_GAME 1)
endif()
# The same for the cache-mode test and the times of src/hw/string.c (docs/first-boot.md): GXB_CACHE_TEST=1 python3 tools/build.py
set(GXB_CACHE_TEST 0)
if("$ENV{GXB_CACHE_TEST}")
  set(GXB_CACHE_TEST 1)
endif()
# And for the graphics test (docs/renderer.md, "The test program"): GXB_GFX_TEST=1 python3 tools/build.py
set(GXB_GFX_TEST 0)
if("$ENV{GXB_GFX_TEST}")
  set(GXB_GFX_TEST 1)
endif()
# And for the sound test (docs/audio.md, "The sound test"): GXB_SOUND_TEST=1 python3 tools/build.py
set(GXB_SOUND_TEST 0)
if("$ENV{GXB_SOUND_TEST}")
  set(GXB_SOUND_TEST 1)
endif()
# And for scripted input, the stage select and the state hash (docs/testing.md, "Developer builds"). Starts the game too:
#   GXB_DEVELOPER=1 python3 tools/build.py
set(GXB_DEVELOPER 0)
if("$ENV{GXB_DEVELOPER}")
  set(GXB_DEVELOPER 1)
  set(GXB_START_GAME 1)
endif()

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

# These read Petari's headers, so they are built like the game.
set(GXB_GAME_SIDE ${GXB_SOURCES})
list(FILTER GXB_GAME_SIDE INCLUDE REGEX "^src/sdk/|^src/port/(layout_asserts|sensor_hits|autopad_game|options/skin|scenes_game|stage_list_game|roam|statehash)\\.cpp$")
list(FILTER GXB_SOURCES EXCLUDE REGEX "^src/sdk/|^src/port/(layout_asserts|sensor_hits|autopad_game|options/skin|scenes_game|stage_list_game|roam|statehash)\\.cpp$")

# --- flags -----------------------------------------------------------------------------------------
# Never add -ffreestanding or -fno-builtin: they turn every sqrtf, fabsf and small copy into a call.

# Needed by everything in src/. The game shares the flags in abi_flags.txt but not the headers and defines, so it
# never links this: it gets its flags from tools/parse_petari.py.
gxb_abi_flags(all GXB_ABI_ALL)
gxb_abi_flags(c\\+\\+ GXB_ABI_CXX)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS cmake/abi_flags.txt)
add_library(gxb_abi INTERFACE)
target_compile_options(gxb_abi INTERFACE
  ${GXB_ABI_ALL} "$<$<COMPILE_LANGUAGE:CXX>:${GXB_ABI_CXX}>"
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
# The profile (docs/performance.md, "PGO"): counted by a training build, tools/build.py --train, and used by every release build. For the
# compiler only: the linker would look for a runtime. A copy with its hash in the name, so that a new profile compiles everything again.
set(GXB_PROFILE)
set(GXB_TRAIN 0)
if("$ENV{GXB_TRAIN}")
  set(GXB_TRAIN 1)
  set(GXB_PROFILE -fprofile-generate "SHELL:-mllvm -disable-vp" "SHELL:-mllvm -static-func-full-module-prefix=false")
elseif(CMAKE_BUILD_TYPE STREQUAL Release AND EXISTS ${CMAKE_SOURCE_DIR}/port/pgo/galaxy.profdata)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS port/pgo/galaxy.profdata)
  file(SHA256 port/pgo/galaxy.profdata hash)
  set(profile ${CMAKE_BINARY_DIR}/profile-${hash}.profdata)
  configure_file(port/pgo/galaxy.profdata ${profile} COPYONLY)
  # What changed since the training has no counts, which is no reason for a warning
  set(GXB_PROFILE -fprofile-use=${profile} "SHELL:-mllvm -static-func-full-module-prefix=false" -Wno-profile-instr-out-of-date
    -Wno-profile-instr-unprofiled -Wno-backend-plugin)
endif()

# --- program ---------------------------------------------------------------------------------------
# The compiler calls memcpy, memset and friends by itself, after LTO has already dropped what looked unused.
# So files that define them are built without LTO.
set(GXB_NO_LTO ${GXB_SOURCES})
list(FILTER GXB_NO_LTO INCLUDE REGEX "^src/hw/string\\.c$|\\.nolto\\.(c|cpp)$")
set(GXB_WITH_LTO ${GXB_SOURCES})
list(REMOVE_ITEM GXB_WITH_LTO ${GXB_NO_LTO} "")

add_library(gxb_nolto OBJECT ${GXB_NO_LTO} cmake/cxxabi.cpp cmake/ctors.cpp)
target_link_libraries(gxb_nolto PRIVATE gxb_port)
# Direct3D and DirectSound call these too and don't expect SSE's or the FPU's registers to change. -fno-builtin is for this
# file only: without it the compiler makes a call of memcpy out of the loop in memcpy.
set_property(SOURCE src/hw/string.c APPEND PROPERTY COMPILE_OPTIONS -fno-builtin -mno-sse -mno-mmx -mno-80387)

add_executable(galaxybox ${GXB_WITH_LTO})
target_compile_options(galaxybox PRIVATE ${GXB_LTO} ${GXB_PROFILE})
set_property(SOURCE src/hw/pgo.cpp APPEND PROPERTY COMPILE_DEFINITIONS GXB_TRAIN=${GXB_TRAIN})
target_link_options(galaxybox PRIVATE ${GXB_LTO})
target_link_libraries(galaxybox PRIVATE gxb_port gxb_nolto)
set_property(SOURCE src/hw/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS GXB_START_GAME=${GXB_START_GAME}
  GXB_CACHE_TEST=${GXB_CACHE_TEST} GXB_GFX_TEST=${GXB_GFX_TEST} GXB_SOUND_TEST=${GXB_SOUND_TEST})
set_property(SOURCE src/hw/chip_error.cpp src/hw/gpu_error.cpp src/hw/video.cpp src/hw/watchdog.cpp APPEND PROPERTY
  COMPILE_DEFINITIONS GXB_GFX_TEST=${GXB_GFX_TEST})
target_link_options(galaxybox PRIVATE "-Wl,--wrap=DbgPrint")  # src/hw/chip_error.cpp
if(GXB_SOUND_TEST OR GXB_DEVELOPER)  # src/hw/audio_memory.h
  set_property(SOURCE src/hw/audio.cpp src/hw/audio_memory.nolto.cpp src/hw/audio_test.cpp APPEND PROPERTY COMPILE_DEFINITIONS GXB_AUDIO_TRACE=1)
endif()
# The only other files that differ in a developer build
if(GXB_DEVELOPER)
  set_property(SOURCE src/hw/pad.cpp src/hw/prof.cpp src/hw/shot.cpp src/sdk/nand/disk_xbox.cpp src/sdk/nand/nand.cpp src/port/autopad.cpp src/port/autopad_game.cpp
    src/port/scenes_game.cpp src/port/settings.cpp src/port/options/game.cpp src/port/stage_list.cpp src/port/stage_list_draw.cpp src/port/stage_list_game.cpp src/port/statehash.cpp src/port/roam.cpp
    src/sdk/dvd/shared.cpp src/sdk/gx/draw.cpp src/sdk/gx/hw.cpp src/sdk/layout/prompts.cpp src/sdk/layout/words.cpp
    third_party/petari/src/Game/LiveActor/LiveActor.cpp third_party/petari/src/Game/LiveActor/Binder.cpp
    third_party/petari/src/Game/System/FileLoader.cpp third_party/petari/src/Game/System/GameSequenceProgress.cpp APPEND PROPERTY COMPILE_DEFINITIONS GXB_DEVELOPER=1)
endif()

# Commit and build kind for the log and the loading screen; the header changes only when they do.
add_custom_target(gxb_build_id
  COMMAND ${CMAKE_COMMAND} -DSOURCE=${CMAKE_SOURCE_DIR} -DVERSION=${PROJECT_VERSION} -DKIND=$<LOWER_CASE:$<CONFIG>>
          -DOUT=${CMAKE_BINARY_DIR}/generated/gxb_build_id.h -P ${CMAKE_SOURCE_DIR}/cmake/build_id.cmake
  BYPRODUCTS ${CMAKE_BINARY_DIR}/generated/gxb_build_id.h
  COMMENT "Checking the build ID" VERBATIM)
add_dependencies(galaxybox gxb_build_id)

include(cmake/opt.cmake OPTIONAL)
include(cmake/petari.cmake)

gxb_link_xbe(galaxybox NAME "Galaxy-Box" TITLE_ID ${GXB_TITLE_ID} STACK ${GXB_MAIN_STACK})
