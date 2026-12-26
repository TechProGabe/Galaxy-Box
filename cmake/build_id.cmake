# Writes the build ID header, only when it changed:
#   cmake -DSOURCE=<repo> -DVERSION=<x.y.z> -DKIND=<release|debug> -DOUT=<header> -P build_id.cmake
execute_process(COMMAND git -C ${SOURCE} describe --always --dirty=+ --abbrev=10 --exclude=*
  OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE failed)
if(failed OR NOT commit)
  set(commit unknown)
endif()
# "+" after the commit: there were changes that aren't in it.
file(CONFIGURE OUTPUT ${OUT} CONTENT "#pragma once\n#define GXB_BUILD_ID \"${VERSION} ${commit} ${KIND}\"\n")
