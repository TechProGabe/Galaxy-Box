# The game: Petari's files, src/sdk/ and the stubs, linked into the target galaxybox.
#
# Which files, in which order and with which flags is decided in tools/parse_petari.py. docs/toolchain.md, "The game in
# the build", has the reasons.
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
file(REAL_PATH third_party/petari GXB_PETARI)  # the Shift-JIS overlay matches resolved paths
if(NOT EXISTS ${GXB_PETARI}/config/RMGE01/splits.txt)
  message(FATAL_ERROR "The game's source is missing. Run: python3 tools/petari.py sync")
endif()

function(gxb_parse_petari OUT)
  execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/parse_petari.py ${ARGN}
    OUTPUT_VARIABLE lines OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  string(REPLACE "\r" "" lines "${lines}")  # Windows
  string(REPLACE "\n" ";" lines "${lines}")
  set(${OUT} "${lines}" PARENT_SCOPE)
endfunction()
gxb_parse_petari(GXB_GAME_SOURCES --print-sources)
gxb_parse_petari(GXB_GAME_CXX_FLAGS --print-flags)
gxb_parse_petari(GXB_GAME_C_FLAGS --print-flags --c)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS tools/parse_petari.py
  ${GXB_PETARI}/configure.py ${GXB_PETARI}/config/RMGE01/splits.txt)
list(TRANSFORM GXB_GAME_SOURCES PREPEND ${GXB_PETARI}/)

# --- Shift-JIS -------------------------------------------------------------------------------------
# Writes a converted copy of every file with non-ASCII strings, and an overlay that makes clang read it.
set(GXB_SJIS ${CMAKE_BINARY_DIR}/sjis)
file(REAL_PATH ${GXB_SJIS} GXB_SJIS)
add_custom_command(OUTPUT ${GXB_SJIS}/sjis.stamp
  BYPRODUCTS ${GXB_SJIS}/converter.id ${GXB_SJIS}/overlay.yaml  # change only when their contents do
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/sjis.py --tree ${GXB_PETARI} --out ${GXB_SJIS}
          --depfile ${GXB_SJIS}.d
  DEPFILE ${GXB_SJIS}.d DEPENDS ${CMAKE_SOURCE_DIR}/tools/sjis.py
  COMMENT "Converting the game's strings to Shift-JIS" VERBATIM)
add_custom_target(gxb_sjis DEPENDS ${GXB_SJIS}/sjis.stamp)

# --- flags -----------------------------------------------------------------------------------------
add_library(gxb_game_flags INTERFACE)
foreach(language CXX C)
  set(flags ${GXB_GAME_${language}_FLAGS})
  # Two flags take their value as the next word; keep each pair together.
  list(JOIN flags "\n" flags)
  string(REGEX REPLACE "(^|\n)(-include|-isystem)\n" "\\1SHELL:\\2 " flags "${flags}")
  string(REPLACE "\n" ";" flags "${flags}")
  foreach(flag IN LISTS flags)
    target_compile_options(gxb_game_flags INTERFACE "$<$<COMPILE_LANGUAGE:${language}>:${flag}>")
  endforeach()
endforeach()
target_compile_options(gxb_game_flags INTERFACE
  "SHELL:-ivfsoverlay ${GXB_SJIS}/overlay.yaml"
  "-ffile-prefix-map=${GXB_PETARI}/=" "-ffile-prefix-map=${CMAKE_SOURCE_DIR}/=")

# --- objects ---------------------------------------------------------------------------------------
# One library, in link order: a file's place decides when its constructors run.
add_library(gxb_game OBJECT cmake/ctors_first.cpp ${GXB_GAME_SOURCES} cmake/ctors_last.cpp)
target_compile_options(gxb_game PRIVATE ${GXB_LTO} ${GXB_PROFILE})
# With counters, the linker takes the first of two weak functions that has some, and Overwrite.cpp's have to win (tools/check_link.py). So the
# files with the ones they replace get none. Nor do the marks, between which there may only be game code
if(GXB_TRAIN)
  set(uncounted JParticle/JPABaseShape JAudio2/JASBank JAudio2/JASBNKParser JAudio2/JASTrack JAudio2/JASWaveArcLoader)
  list(TRANSFORM uncounted REPLACE "(.+)" "${GXB_PETARI}/src/JSystem/\\1.cpp")
  set_property(SOURCE cmake/ctors_first.cpp cmake/ctors_last.cpp ${uncounted} APPEND PROPERTY COMPILE_OPTIONS -fno-profile-generate)
endif()
# A local variable of up to 16 bytes (a vector, not an array) that the game reads before it has a value is 0, and not what an interrupt left
# on the stack. docs/nonmatching.md, "Vectors without a value"
target_compile_options(gxb_game PRIVATE -ftrivial-auto-var-init=zero -ftrivial-auto-var-init-max-size=16)
# Ours print nothing for a null string (src/sdk/clib.cpp). Not a flag in tools/parse_petari.py: tests that build game files for this
# computer use its own printf.
target_compile_definitions(gxb_game PRIVATE snprintf=gxb_snprintf sprintf=gxb_sprintf vsnprintf=gxb_vsnprintf)

# src/sdk/ and the layout checks use the game's headers and flags. The stubs are weak, which only works without LTO.
set(GXB_SDK_SOURCES ${GXB_GAME_SIDE})
list(REMOVE_ITEM GXB_SDK_SOURCES src/sdk/stubs.cpp)
add_library(gxb_sdk OBJECT ${GXB_SDK_SOURCES})
target_compile_options(gxb_sdk PRIVATE ${GXB_LTO} ${GXB_PROFILE})
add_library(gxb_stubs OBJECT src/sdk/stubs.cpp)
set_source_files_properties(src/port/layout_asserts.cpp PROPERTIES COMPILE_OPTIONS "-O2;-DGXB_GAME_BUILD")

foreach(target gxb_game gxb_sdk gxb_stubs)
  target_link_libraries(${target} PRIVATE gxb_game_flags)
  add_dependencies(${target} gxb_sjis)  # first, but no reason by itself to compile anything again
  get_target_property(sources ${target} SOURCES)
  set_property(SOURCE ${sources} APPEND PROPERTY OBJECT_DEPENDS ${GXB_SJIS}/converter.id)
  target_link_libraries(galaxybox PRIVATE ${target})
endforeach()
target_include_directories(gxb_sdk PRIVATE src)
# Our own code gets warnings again, but Petari's headers don't.
target_compile_options(gxb_sdk PRIVATE -Wall -Wextra -Wno-unknown-pragmas)
foreach(prefix revolution JSystem nw4r Game RVLFaceLib)
  target_compile_options(gxb_sdk PRIVATE --system-header-prefix=${prefix})
endforeach()

# Nothing calls the game unless GXB_START_GAME is set, so say that it is wanted.
target_link_options(galaxybox PRIVATE "-Wl,--require-defined=__Z11gxbGameMainv"
  "-Wl,--error-limit=0"  # name every missing function, not the first 20; tools/stubs.py reads the list
  "-Wl,--wrap=__main")  # cmake/ctors.cpp has ours; the C library's sits in an object that is always needed

# Fails the build, and removes the program, if the link went wrong in a way nothing else would notice.
add_custom_command(TARGET galaxybox POST_BUILD
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_link.py ${CMAKE_BINARY_DIR}
  VERBATIM)
