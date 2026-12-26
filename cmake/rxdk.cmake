# CMake toolchain file for RXDK's clang. tools/build.py passes GXB_LLVM, GXB_SDK, GXB_RXDK and GXB_DOTNET.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR i686)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)  # a test program couldn't link without our libraries
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES GXB_LLVM)

if(CMAKE_HOST_WIN32)
  set(GXB_EXE .exe)
endif()
set(CMAKE_C_COMPILER ${GXB_LLVM}/bin/clang${GXB_EXE})
set(CMAKE_CXX_COMPILER ${GXB_LLVM}/bin/clang++${GXB_EXE})
set(CMAKE_AR ${GXB_LLVM}/bin/llvm-ar${GXB_EXE} CACHE FILEPATH "")
set(CMAKE_RANLIB ${GXB_LLVM}/bin/llvm-ranlib${GXB_EXE} CACHE FILEPATH "")
set(GXB_CLANG_LIB ${GXB_LLVM}/lib/clang/24)

# The flags marked WHERE in abi_flags.txt, as a list.
function(gxb_abi_flags WHERE OUT)
  file(STRINGS ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/abi_flags.txt flags REGEX "^${WHERE} ")
  if(NOT flags)
    message(FATAL_ERROR "cmake/abi_flags.txt has no '${WHERE}' flags")
  endif()
  list(TRANSFORM flags REPLACE "^${WHERE} +" "")
  set(${OUT} "${flags}" PARENT_SCOPE)
endfunction()

gxb_abi_flags(target GXB_ABI_TARGET)
list(JOIN GXB_ABI_TARGET " " CMAKE_C_FLAGS_INIT)
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_C_FLAGS_INIT}")

# Windows can't take a command line with the game's 1,800 object files.
set(CMAKE_NINJA_FORCE_RESPONSE_FILE ON CACHE INTERNAL "")
