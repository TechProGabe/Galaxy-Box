# gxb_link_xbe(<target> NAME <title name> TITLE_ID <8 hex digits> STACK <bytes>)
#
# Links an executable target the way RXDK needs and turns it into <build>/default.xbe with default.map.

# libcppnothrow, never libcpp: that one carries about 200 KB of exception tables. What's missing is in cxxabi.cpp.
set(GXB_LIBRARIES cppnothrow c xapi d3d8 xgraphics dsound kernel)

# Objects come before the libraries, so a function we define replaces the library's.
set(CMAKE_CXX_LINK_EXECUTABLE
  "<CMAKE_CXX_COMPILER> <FLAGS> <LINK_FLAGS> <OBJECTS> <LINK_LIBRARIES> -o <TARGET>")

function(gxb_link_xbe target)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "NAME;TITLE_ID;STACK" "")
  set(out ${CMAKE_BINARY_DIR})
  set(libs)
  foreach(name IN LISTS GXB_LIBRARIES)
    list(APPEND libs ${GXB_SDK}/lib/lib${name}.lib)
  endforeach()

  # DirectSound makes its objects with the program's `new`, and ours is the game's. src/hw/audio_memory.nolto.cpp says what these names are.
  set(dsound ${GXB_SDK}/lib/libdsound.lib)
  set(own_dsound ${out}/libdsound_gxb.lib)
  add_custom_command(OUTPUT ${own_dsound}
    COMMAND ${GXB_LLVM}/bin/llvm-objcopy${GXB_EXE}
            --redefine-sym __Znwj=_gxb_dsound_new --redefine-sym __Znaj=_gxb_dsound_new
            --redefine-sym __ZdlPv=_gxb_dsound_delete --redefine-sym __ZdaPv=_gxb_dsound_delete
            --redefine-sym __imp__ExAllocatePool@4=_gxb_dsound_pool
            --redefine-sym __imp__MmAllocateContiguousMemoryEx@20=_gxb_dsound_contiguous
            --redefine-sym __imp__KeConnectInterrupt@4=_gxb_dsound_connect
            ${dsound} ${own_dsound}
    DEPENDS ${dsound} ${CMAKE_SOURCE_DIR}/cmake/xbe.cmake
    COMMENT "Giving DirectSound its own memory" VERBATIM)
  add_custom_target(own_dsound DEPENDS ${own_dsound})
  add_dependencies(${target} own_dsound)
  list(TRANSFORM libs REPLACE "^.*/libdsound\\.lib$" "${own_dsound}")

  set_target_properties(${target} PROPERTIES OUTPUT_NAME default SUFFIX .exe RUNTIME_OUTPUT_DIRECTORY ${out}
    LINK_DEPENDS "${libs}")
  target_link_options(${target} PRIVATE
    -nostdlib -nostartfiles "--ld-path=${GXB_LLVM}/bin/ld.lld${GXB_EXE}"
    # Not `start`: that entry runs main() without XAPI, so without a heap, thread-local storage or drives.
    -e XapiTitleStartup
    -Wl,--image-base=0x10000 -Wl,--gc-sections
    -Wl,-S                      # debug data would be loaded into RAM; this also drops .buildid
    -Wl,--no-insert-timestamp   # the same input gives the same file
    -Wl,-Map=${out}/default.map)
  if(CMAKE_BUILD_TYPE STREQUAL Release)
    target_link_options(${target} PRIVATE
      # Without this, LTO silently uses a kind of thread-local storage the Xbox lacks.
      -Wl,-mllvm,-emulated-tls
      -Wl,-mllvm,-import-instr-limit=10  # D-22
      # With a profile: no .text$hot and .text$unlikely, and nothing ordered by who calls whom. The game's code has to stay between its marks,
      # where src/hw/crash.cpp lets it divide by 0
      -Wl,-mllvm,-profile-guided-section-prefix=false
      -Wl,-Xlink=/call-graph-profile-sort:no
      -Wl,--thinlto-cache-dir=${out}/lto-cache)
  endif()
  target_link_libraries(${target} PRIVATE
    -Wl,--whole-archive ${GXB_SDK}/lib/libcompat.lib -Wl,--no-whole-archive
    -Wl,--start-group ${libs} ${GXB_CLANG_LIB}/lib/windows/libclang_rt.builtins-i386.a -Wl,--end-group)

  # imagebld's own file has the path of this folder in it and somebody's logo, so tools/xbe_header.py makes default.xbe from it and deletes it.
  # /LIMITMEM sets the 64 MB flag. /DONTMOUNTUD: we don't use the utility drive, and mounting it may format it.
  # /TITLEIMAGE: our picture as a section of its own, which isn't in memory while the game runs. XAPI writes it beside the saves at start, and the
  # dashboard shows it there. Some dashboards also read it from here for their list of games.
  add_custom_command(OUTPUT ${out}/default.xbe
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/src/sdk/nand/save_image.py --xbx ${out}/pictures
    COMMAND ${CMAKE_COMMAND} -E env DOTNET_ROOT=${GXB_DOTNET} ${GXB_RXDK}/tools/imagebld${GXB_EXE}
            /in:${out}/default.exe /out:${out}/imagebld.xbe /nologo /nolibwarn /LIMITMEM /DONTMOUNTUD
            /STACK:${arg_STACK} /TESTID:0x${arg_TITLE_ID} /TESTNAME:${arg_NAME}
            /TITLEIMAGE:${out}/pictures/TitleImage.xbx
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/xbe_header.py ${out}/imagebld.xbe ${out}/default.xbe
    COMMAND ${CMAKE_COMMAND} -DXBE=${out}/default.xbe -DTITLE_ID=${arg_TITLE_ID} -DSTACK=${arg_STACK}
            -P ${CMAKE_SOURCE_DIR}/cmake/check_xbe.cmake
    DEPENDS ${target} ${CMAKE_SOURCE_DIR}/cmake/check_xbe.cmake ${CMAKE_SOURCE_DIR}/tools/xbe_header.py
            ${CMAKE_SOURCE_DIR}/src/sdk/nand/save_image.py ${CMAKE_SOURCE_DIR}/assets/title_image.png
            ${CMAKE_SOURCE_DIR}/src/port/splash_simple.cpp  # its letters are in the header's picture
    COMMENT "Making default.xbe" VERBATIM)
  add_custom_target(xbe ALL DEPENDS ${out}/default.xbe)
endfunction()
