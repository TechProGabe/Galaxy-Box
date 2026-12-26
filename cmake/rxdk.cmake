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

# -nostdinc also drops clang's own headers; CMakeLists.txt adds them back.
set(CMAKE_C_FLAGS_INIT "-target i686-pc-windows-gnu -march=pentium3 -nostdinc")
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_C_FLAGS_INIT}")

# Windows can't take a command line with the game's 1,800 object files.
set(CMAKE_NINJA_FORCE_RESPONSE_FILE ON CACHE INTERNAL "")
