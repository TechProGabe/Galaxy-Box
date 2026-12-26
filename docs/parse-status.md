# Parse status

Written by `python3 tools/parse_petari.py --report`. Don't edit by hand; notes belong in [toolchain.md](toolchain.md).

Petari's RMGE01 file list from its `configure.py`, compiled with the pinned RXDK clang. "Builds" means an object file came out,
at `-O2` without LTO. How they link is in [toolchain.md](toolchain.md#the-game-in-the-build).

| part | files | parse | build |
|---|---|---|---|
| Game | 1609 | 1609 | 1609 |
| JSystem | 169 | 169 | 169 |
| nw4r | 28 | 28 | 28 |
| **total** | 1806 | 1806 | 1806 |

## Files that fail

| file | parses | first error | why |
|---|---|---|---|

## Left out

- `src/nw4r/ut/ut_RomFont.cpp`: nothing makes a RomFont, and the disc has none of its functions; most have no body in Petari
