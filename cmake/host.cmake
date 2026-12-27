# The host build: the port layer as a 32-bit Linux program. Run it through tools/build_host.py, which passes the pinned
# tools, the Linux libraries and the flags. Included by CMakeLists.txt, which has already listed src/ in GXB_SOURCES.
#
# Adding a file:
#   src/<any folder not below>/          is in both builds, unchanged. It may include only C headers, gxb/ and its own
#   src/sdk/                             is in both. Here it gets the game's flags and Petari's headers, and no Linux ones
#   src/math/                            is in both. Here Petari's mtx.h comes first, so a prototype that differs is an error
#   src/host/                            is only in this one: H02's gx_record.cpp and stand-ins for hardware
#   src/hw/, src/nv2a/                   is only in the Xbox build. Name it in one of the two lists below
if(NOT GXB_HOST_SYSROOT)
  message(FATAL_ERROR "Build with: python3 tools/build_host.py")
endif()

# Files in src/hw/ and src/nv2a/ that need no Xbox and are used here as they are.
set(GXB_HOST_SHARED
  src/hw/gpu_free.cpp)

# Xbox-only files, each with what stands in for it here. "none" means nothing here needs it.
set(GXB_HOST_REPLACED
  src/hw/main.cpp=src/host/main.cpp  # with files.cpp, log.cpp, pools.cpp for its log, clock and memory
  src/hw/clock.cpp=src/host/log.cpp
  src/hw/video.cpp=src/sdk/vi/host_display.cpp
  src/hw/mem.cpp=src/host/pools.cpp
  src/hw/mem_cache_test.cpp=none
  src/hw/string.c=none  # Linux has its own
  src/hw/loading_music.cpp=none
  src/hw/splash.cpp=none  # src/port/splash/ has the picture
  src/hw/string_test.cpp=none
  src/hw/pack.cpp=src/host/pack.cpp
  src/nv2a/device.cpp=none
  src/nv2a/driver.cpp=none
  src/nv2a/gfx_test.cpp=none
  src/nv2a/gfx_test_loop.cpp=none
  src/nv2a/targets.cpp=none
  src/nv2a/tiles.cpp=none
  src/hw/pad.cpp=src/sdk/wpad/kpad.cpp
  src/hw/audio.cpp=src/sdk/ax/host_audio.cpp
  src/hw/audio_test.cpp=none
  src/hw/code_repair.cpp=none  # Linux loads the program itself
  src/hw/log.cpp=src/host/log.cpp
  src/hw/crash.cpp=src/host/log.cpp  # Linux reports a crash itself
  src/hw/watchdog.cpp=src/host/log.cpp
)

set(xbox_only ${GXB_SOURCES})
list(FILTER xbox_only INCLUDE REGEX "^src/(hw|nv2a)/")
list(FILTER GXB_SOURCES EXCLUDE REGEX "^src/(hw|nv2a)/|^src/port/stages?_(list|list_draw|list_game|game)\\.cpp$")  # the list of stages is nothing without the game
list(REMOVE_ITEM GXB_SOURCES src/sdk/dvd/load.cpp)  # loads into the game's own heaps. tests/dvd/ runs it
list(REMOVE_ITEM GXB_SOURCES src/sdk/dvd/scene_files.cpp src/sdk/dvd/shared.cpp src/sdk/mem/beside.cpp src/sdk/mem/let_go.cpp)  # for the same heaps
list(REMOVE_ITEM GXB_SOURCES src/sdk/particle/check.cpp src/sdk/particle/draw.cpp src/sdk/particle/pool.cpp)  # need the game's JParticle. tests/particle/ runs them
list(REMOVE_ITEM GXB_SOURCES src/sdk/ax/ai.cpp src/sdk/ax/remote.cpp src/sdk/ax/stream.cpp src/sdk/ax/voices.cpp src/sdk/ax/waves.cpp src/sdk/thp/game.cpp)  # they call the game's JAudio2. tests/audio/ runs them
foreach(pair IN LISTS GXB_HOST_REPLACED)
  string(REGEX MATCH "^([^=]+)=(.+)$" ok "${pair}")
  set(stand_in ${CMAKE_MATCH_2})
  if(NOT EXISTS ${CMAKE_SOURCE_DIR}/${CMAKE_MATCH_1} OR NOT (stand_in STREQUAL none OR EXISTS ${CMAKE_SOURCE_DIR}/${stand_in}))
    message(FATAL_ERROR "cmake/host.cmake: ${pair}: no such file")
  endif()
  list(REMOVE_ITEM xbox_only ${CMAKE_MATCH_1})
endforeach()
list(REMOVE_ITEM xbox_only ${GXB_HOST_SHARED} "")
if(xbox_only)  # not an error: whoever adds hardware code shouldn't have to stop for this build
  message(NOTICE "Not in the host build, and not listed in cmake/host.cmake: ${xbox_only}")
endif()
file(GLOB_RECURSE host_sources RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS src/host/*.c src/host/*.cpp)

# --- flags -----------------------------------------------------------------------------------------
option(GXB_HOST_ASAN "Address and undefined-behavior checks" OFF)
set(GXB_HOST_SANITIZE)
if(GXB_HOST_ASAN)
  set(GXB_HOST_SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
endif()
set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG -g1")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG -g1")

# Linux's own headers, for everything here. The game's files don't get them (tools/build_host.py --print-flags).
add_library(gxb_linux INTERFACE)
target_compile_options(gxb_linux INTERFACE ${GXB_HOST_SANITIZE} -Wall -Wextra
  "-ffile-prefix-map=${CMAKE_SOURCE_DIR}/="
  # As options, because CMake leaves out folders that it thinks the compiler searches anyway; -nostdinc says otherwise.
  "SHELL:-isystem ${GXB_LLVM}/lib/clang/24/include" "SHELL:-isystem ${GXB_HOST_SYSROOT}/include/i386-linux-gnu"
  "SHELL:-isystem ${GXB_HOST_SYSROOT}/include"
  $<$<COMPILE_LANGUAGE:CXX>:-std=c++17> $<$<COMPILE_LANGUAGE:C>:-std=gnu11>)
target_include_directories(gxb_linux INTERFACE include src ${CMAKE_BINARY_DIR}/generated)

# As in CMakeLists.txt: gxb_abi for everything with the Xbox's data layout, gxb_port for our own code.
add_library(gxb_abi INTERFACE)
target_compile_options(gxb_abi INTERFACE
  "$<$<COMPILE_LANGUAGE:C>:${GXB_HOST_FLAGS_C}>" "$<$<COMPILE_LANGUAGE:CXX>:${GXB_HOST_FLAGS_CXX}>")
target_compile_definitions(gxb_abi INTERFACE GXB_HOST=1 GXB_TITLE_ID=0x${GXB_TITLE_ID}u GXB_TITLE_ID_TEXT="${GXB_TITLE_ID}"
  GXB_DEBUG=0)
add_library(gxb_port INTERFACE)
target_link_libraries(gxb_port INTERFACE gxb_abi gxb_linux)
# -fms-compatibility hides __GNUC__, and then Linux's headers don't parse. This is clang's usual value.
target_compile_options(gxb_port INTERFACE -fgnuc-version=4.2.1 $<$<COMPILE_LANGUAGE:C>:-D__STDC__=1>)

# For src/sdk/. "SHELL:" keeps CMake from dropping the second of two equal words, such as -isystem.
add_library(gxb_sdk INTERFACE)
foreach(language C CXX)
  list(TRANSFORM GXB_HOST_SDK_FLAGS_${language} REPLACE "(.+)" "\"\\1\"" OUTPUT_VARIABLE flags)  # a path may have a space
  list(JOIN flags " " flags)
  target_compile_options(gxb_sdk INTERFACE "$<$<COMPILE_LANGUAGE:${language}>:SHELL:${flags}>")
endforeach()
target_compile_options(gxb_sdk INTERFACE ${GXB_HOST_SANITIZE} "-ffile-prefix-map=${CMAKE_SOURCE_DIR}/=")
target_compile_definitions(gxb_sdk INTERFACE GXB_HOST=1 GXB_DEBUG=0)
target_include_directories(gxb_sdk INTERFACE src)

# --- program ---------------------------------------------------------------------------------------
# The one file that shares structs with Linux, so it is built with Linux's own layout. See src/host/linux.h.
set(linux_layout src/host/linux.cpp)
list(REMOVE_ITEM host_sources ${linux_layout})
add_library(gxb_host_linux OBJECT ${linux_layout})
target_link_libraries(gxb_host_linux PRIVATE gxb_linux)
target_compile_options(gxb_host_linux PRIVATE -march=pentium3 -nostdinc -fno-pic -fno-exceptions -fno-rtti -D_FILE_OFFSET_BITS=64)

set(host_objects gxb_host_linux)
foreach(folder sdk math)
  set(sources_${folder} ${GXB_SOURCES})
  list(FILTER sources_${folder} INCLUDE REGEX "^src/${folder}/")
  if(sources_${folder})
    list(REMOVE_ITEM GXB_SOURCES ${sources_${folder}})
    add_library(gxb_host_${folder} OBJECT ${sources_${folder}})
    list(APPEND host_objects gxb_host_${folder})
  endif()
endforeach()
if(TARGET gxb_host_sdk)
  target_link_libraries(gxb_host_sdk PRIVATE gxb_sdk)
endif()
if(TARGET gxb_host_math)
  target_link_libraries(gxb_host_math PRIVATE gxb_port)
  target_compile_options(gxb_host_math PRIVATE
    "SHELL:-isystem ${GXB_PETARI}/libs/RVL_SDK/include" "SHELL:-include revolution/mtx.h")
endif()

add_executable(galaxybox ${GXB_SOURCES} ${GXB_HOST_SHARED} ${host_sources})
target_link_libraries(galaxybox PRIVATE gxb_port ${host_objects})

set_source_files_properties(src/host/wide.cpp PROPERTIES COMPILE_OPTIONS -fno-builtin)
set_target_properties(galaxybox PROPERTIES OUTPUT_NAME galaxybox-host)

add_custom_target(gxb_build_id
  COMMAND ${CMAKE_COMMAND} -DSOURCE=${CMAKE_SOURCE_DIR} -DVERSION=${PROJECT_VERSION} -DKIND=host
          -DOUT=${CMAKE_BINARY_DIR}/generated/gxb_build_id.h -P ${CMAKE_SOURCE_DIR}/cmake/build_id.cmake
  BYPRODUCTS ${CMAKE_BINARY_DIR}/generated/gxb_build_id.h
  COMMENT "Checking the build ID" VERBATIM)
add_dependencies(galaxybox gxb_build_id)

# Everything is named here, so nothing comes from the computer that builds. A fixed address, the same in every run.
set(lib ${GXB_HOST_SYSROOT}/lib)
set(sanitizers)
if(GXB_HOST_ASAN)
  set(sanitizers -Wl,--whole-archive ${lib}/libclang_rt.asan-i386.a ${lib}/libclang_rt.asan_static-i386.a -Wl,--no-whole-archive
    -Wl,--export-dynamic)
endif()
set(CMAKE_CXX_LINK_EXECUTABLE
  "<CMAKE_CXX_COMPILER> <LINK_FLAGS> ${lib}/crt1.o ${lib}/crti.o <OBJECTS> <LINK_LIBRARIES> ${lib}/crtn.o -o <TARGET>")
target_link_options(galaxybox PRIVATE --target=i686-linux-gnu -nostdlib -no-pie "--ld-path=${GXB_LLVM}/bin/ld.lld${CMAKE_HOST_EXECUTABLE_SUFFIX}"
  -Wl,--dynamic-linker=${lib}/ld-linux.so.2 -Wl,-rpath,${lib} -Wl,-z,noexecstack)
target_link_libraries(galaxybox PRIVATE ${sanitizers} ${lib}/libclang_rt.builtins-i386.a
  ${lib}/libm.so.6 ${lib}/libc.so.6 ${lib}/libc_nonshared.a ${lib}/ld-linux.so.2 ${lib}/libgcc_s.so.1)
