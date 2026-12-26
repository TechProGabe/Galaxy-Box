# Parse status

Written by `python3 tools/parse_petari.py --report`. Don't edit by hand; notes belong in [toolchain.md](toolchain.md).

Petari's RMGE01 file list from its `configure.py`, compiled with the pinned RXDK clang. "Builds" means an object file came out,
at `-O2` without LTO. Nothing here has been linked into a program or run.

| part | files | parse | build |
|---|---|---|---|
| Game | 1609 | 1606 | 1606 |
| JSystem | 169 | 169 | 169 |
| nw4r | 29 | 29 | 29 |
| **total** | 1807 | 1804 | 1804 |

## Files that fail

| file | parses | first error | why |
|---|---|---|---|
| `src/Game/System/StoryProgressTable.cpp` | no | `2`: 'assets/StoryProgressTable.hpp' file not found | table comes from the disc's main.dol; needs P05 and D06 |
| `src/Game/System/PowerStarNumTable.cpp` | no | `2`: 'assets/PowerStarNumTable.hpp' file not found | table comes from the disc's main.dol; needs P05 and D06 |
| `src/Game/System/ErrorMessageArchive.cpp` | no | `2`: 'assets/ErrorMessageArchive.hpp' file not found | table comes from the disc's main.dol; needs P05 and D06 |

## Files that build but are not finished

These hold only Metrowerks assembly, so with clang they compile to nothing. A file that uses one builds cleanly and is still wrong.
D04 writes the bodies. More on each: [Math helpers with no body](nonmatching.md#math-helpers-with-no-body).

Assembly under `__MWERKS__` with no `#else`:


Functions that must return a value and don't (`-Wreturn-type`). When this list is empty, D04 can turn on `-Werror=return-type`; until
then it would fail nearly every file, because `JMath.hpp` is included almost everywhere:

