# Fails the build if an XBE's header isn't what we asked for.
#   cmake -DXBE=<file> -DTITLE_ID=<8 hex digits> -DSTACK=<bytes> -P check_xbe.cmake
cmake_minimum_required(VERSION 3.28)

function(read_u32 offset out)
  math(EXPR offset "${offset}")  # file() doesn't understand hex
  file(READ ${XBE} hex OFFSET ${offset} LIMIT 4 HEX)
  string(REGEX REPLACE "(..)(..)(..)(..)" "0x\\4\\3\\2\\1" hex "${hex}")
  math(EXPR value "${hex}")
  set(${out} ${value} PARENT_SCOPE)
endfunction()

function(fail why)
  file(REMOVE ${XBE})  # nobody should be able to copy it to a console
  message(FATAL_ERROR "bad XBE: ${why}")
endfunction()

file(READ ${XBE} magic LIMIT 4 HEX)
if(NOT magic STREQUAL "58424548")  # XBEH
  fail("not an XBE")
endif()
read_u32(0x104 base)
read_u32(0x118 certificate)
read_u32(0x11C section_count)
read_u32(0x120 sections)
read_u32(0x124 init_flags)
read_u32(0x130 stack)

math(EXPR limit_64mb "${init_flags} & 4")
if(NOT limit_64mb)
  fail("the 64 MB flag is not set")
endif()
if(NOT stack EQUAL STACK)
  fail("main stack is ${stack} bytes, not ${STACK}")
endif()
math(EXPR at "${certificate} - ${base} + 8")
read_u32(${at} title_id)
math(EXPR wanted "0x${TITLE_ID}")
if(NOT title_id EQUAL wanted)
  fail("the title ID is ${title_id}, not ${wanted}")
endif()

math(EXPR last "${section_count} - 1")
foreach(i RANGE ${last})
  math(EXPR at "${sections} - ${base} + 56 * ${i} + 20")
  read_u32(${at} name_address)
  math(EXPR at "${name_address} - ${base}")
  file(READ ${XBE} name OFFSET ${at} LIMIT 9 HEX)
  if(name STREQUAL "2e65685f6672616d65")  # .eh_frame
    fail("it has exception tables (.eh_frame)")
  endif()
endforeach()
