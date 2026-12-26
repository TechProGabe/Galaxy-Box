# Parse status

Written by `python3 tools/parse_petari.py --report`. Don't edit by hand; notes belong in [toolchain.md](toolchain.md).

Petari's RMGE01 file list from its `configure.py`, compiled with the pinned RXDK clang. "Builds" means an object file came out,
at `-O2` without LTO. Nothing here has been linked into a program or run.

| part | files | parse | build |
|---|---|---|---|
| Game | 1609 | 1606 | 1605 |
| JSystem | 169 | 167 | 167 |
| nw4r | 29 | 29 | 29 |
| **total** | 1807 | 1802 | 1801 |

## Files that fail

| file | parses | first error | why |
|---|---|---|---|
| `src/Game/System/StoryProgressTable.cpp` | no | `2`: 'assets/StoryProgressTable.hpp' file not found | table comes from the disc's main.dol; needs P05 and D06 |
| `src/Game/System/PowerStarNumTable.cpp` | no | `2`: 'assets/PowerStarNumTable.hpp' file not found | table comes from the disc's main.dol; needs P05 and D06 |
| `src/Game/System/ErrorMessageArchive.cpp` | no | `2`: 'assets/ErrorMessageArchive.hpp' file not found | table comes from the disc's main.dol; needs P05 and D06 |
| `src/Game/Util/MathUtil.cpp` | yes | `1632`: invalid instruction mnemonic 'frsqrte' | PowerPC assembly; needs D04 |
| `src/JSystem/J3DGraphAnimator/J3DMtxBuffer.cpp` | no | `224`: unknown token in expression | PowerPC assembly; needs D04 |
| `src/JSystem/J3DGraphBase/J3DTransform.cpp` | no | `75`: expected '(' after 'asm' | PowerPC assembly; needs D04 |

## Files that build but are not finished

These hold only Metrowerks assembly, so with clang they compile to nothing. A file that uses one builds cleanly and is still wrong.
D04 writes the bodies. More on each: [Math helpers with no body](nonmatching.md#math-helpers-with-no-body).

Assembly under `__MWERKS__` with no `#else`:

- `src/Game/Util/MathUtil.cpp:1159`
- `src/Game/Util/MathUtil.cpp:1192`
- `src/Game/Util/MathUtil.cpp:1208`
- `src/JSystem/J3DGraphAnimator/J3DAnimation.cpp:518`
- `src/JSystem/J3DGraphBase/J3DShapeMtx.cpp:527`
- `src/JSystem/J3DGraphBase/J3DShapeMtx.cpp:552`
- `src/JSystem/J3DGraphBase/J3DStruct.cpp:18`
- `src/JSystem/J3DGraphBase/J3DTransform.cpp:76`
- `src/JSystem/J3DGraphBase/J3DTransform.cpp:265`
- `src/JSystem/J3DGraphBase/J3DTransform.cpp:301`
- `src/JSystem/J3DGraphBase/J3DTransform.cpp:327`
- `src/JSystem/J3DGraphBase/J3DTransform.cpp:406`
- `src/JSystem/JMath/JMath.cpp:24`
- `src/JSystem/JMath/JMath.cpp:58`
- `src/JSystem/JMath/JMath.cpp:75`
- `libs/JSystem/include/JSystem/J3DGraphAnimator/J3DMtxBuffer.hpp:88`
- `libs/JSystem/include/JSystem/J3DGraphBase/J3DDrawBuffer.hpp:12`
- `libs/JSystem/include/JSystem/J3DGraphBase/J3DStruct.hpp:68`
- `libs/JSystem/include/JSystem/JMath/JMath.hpp:13`
- `libs/JSystem/include/JSystem/JMath/JMath.hpp:28`
- `libs/JSystem/include/JSystem/JMath/JMath.hpp:76`
- `libs/JSystem/include/JSystem/JMath/JMath.hpp:88`
- `libs/JSystem/include/JSystem/JMath/JMath.hpp:102`
- `libs/JSystem/include/JSystem/JMath/JMath.hpp:124`

Functions that must return a value and don't (`-Wreturn-type`). When this list is empty, D04 can turn on `-Werror=return-type`; until
then it would fail nearly every file, because `JMath.hpp` is included almost everywhere:

- `libs/JSystem/include/JSystem/J3DGraphBase/J3DDrawBuffer.hpp:34`
- `libs/JSystem/include/JSystem/JMath/JMath.hpp:24`
- `libs/JSystem/include/JSystem/JMath/JMath.hpp:56`
- `src/Game/Util/MathUtil.cpp:1178`
- `src/JSystem/J3DGraphAnimator/J3DAnimation.cpp:552`
