# Objects that don't match on the USA disc

Petari marks an object as matching when it compiles to the same bytes as the original. The ones below are not proven, so
they are the first suspects when the game behaves wrong.

## Summary

- **587 of 2,196 objects don't match on USA (RMGE01).** That is exactly the number in the plan. Petari is at `91e1a3a7`.
- 508 are code we compile: 461 game, 41 JSystem, 6 nw4r. The other 79 are Wii SDK, Metrowerks or Mii code: 41 get replaced or
  stubbed, 38 are in libraries we [drop](toolchain.md).
- 222 of the 587 do match on the Korean disc, 187 of them with every function the same size on USA. Those are probably right already.
- 363 match on no version. That is where the risk is.
- 30 objects were read in full. 6 had nothing to report. The rest are [below](#the-30-read-by-hand).

"Matches" only proves the PowerPC build. The worst problems found are in code that matches and still breaks on x86.

| | what | effect if ignored |
|---|---|---|
| 1 | [Math helpers with empty bodies outside Metrowerks](#math-helpers-with-no-body), including `TVec3<f32>::operator=`. **Fixed** (D02, D04) | Compiled quietly. Copying a vector did nothing |
| 2 | [Bitfields also read as whole words](#bitfields-read-as-whole-words) | Wrong hit damage type, wrong audio bus and pan, wrong player flags, wrong collision filter. Fixed by D07 |
| 3 | `KCollision.cpp:91` tells "already set up" from the top bit of a pointer | Second object using the same collision file corrupts it, if the heap is below `0x80000000`. Fixed by D07 |
| 4 | `StarPointerFunction::forceOutsideScreenEdge` has no body | USA build does not link. Written in D05 |
| 5 | `JKRDvdRipper.cpp:237` tests a function's address instead of calling it | A failed disc read retries forever. Fixed in D05 |

### How sure is each finding

- **Proven**: follows from the source alone.
- **Suspicion**: looks wrong, but the original may do the same. We have no original binary to compare with. Test before changing it.

## Problems that hit many files

### Math helpers with no body

**Fixed in D02 and D04.** Dozens of functions held only Metrowerks assembly, with nothing for any other compiler. The worst was
`TVec3<f32>::operator=`: copying a vector did nothing, and since it returns `void`, clang gave no warning. Eight more
(`JMathInlineVEC::PSVECAdd` and so on, used in hundreds of files) and `MR::fastSqrtf` were only declared.

- Small ones have C next to the assembly, in the patches. Matrix kernels and the SDK's `PSMTX`, `PSVEC`, `PSQUAT` and `C_` functions that the game
  links are in `src/math/`, behind `gxb_math.h`, for O06 to replace with SSE.
- `tests/math/check_assembly.py` fails if a function has assembly and no other body, or if the game calls SDK math we don't have. It finds 56 places in plain Petari.
- `tests/math/test_math.py` runs that check, then runs Petari's assembly in a small interpreter beside our C. When both round after each multiply and
  each add, the results have the same bits, for ordinary, zero, denormal and huge input and with the output on top of an input. A second set of tests uses
  separate formulas in double precision.
- `-Werror=return-type` is in `cmake/abi_flags.txt`. It catches only functions that return a value, and does nothing beside `-w`.

#### Math on x86

Where results differ from the Wii, on purpose:

| what | Wii | here |
|---|---|---|
| Multiply-add | rounds once | rounds twice. The last bits differ nearly everywhere, so a state hash from a Wii can't match ours |
| Differences that cancel, such as the determinant of a flat matrix | may leave a tiny rest | more often exactly 0, so `PSMTXInverse` says "no inverse" more often |
| `frsqrte`, `fres` followed by a refining step (`fastSqrtf`, `JMASqrt`, `PSVECNormalize`, `PSVECMag`, `PSVECDistance`, `PSMTXInverse`, `PSMTXQuat`, rotations) | right to the last bit or two | exact value, rounded |
| `JMAFastSqrt`, `JMath::fastReciprocal` | estimate only, good to about 12 bits | exact value, rounded |
| Square root or length of infinity, or of a vector too long to square | NaN, from the refining step | infinity. `PSVECNormalize` then gives 0 for the finite parts |
| Sign of zero when two equal numbers cancel in `PSVECKillElement` and Hermite interpolation, or from a matrix product | can be -0 | can be 0 |
| Third column of `PSMTXConcat` when a translation is infinite or NaN | NaN | the finite value |
| `f32` to `u8`, `u16` or `s16` with `OSf32to...` of NaN | not known; needs a Wii | 0 |

The same on both: a square root returns its input when that is zero, negative or NaN, and callers rely on it (`MarioWalk.cpp:393`). Normalizing a zero
vector gives NaN. The Wii's start-up code turns on the mode that flushes denormal results to zero; setting FTZ in `MXCSR` does the same (S02, S04).

What the pinned clang does with `-march=pentium3`, from all 1,804 objects that built then, at `-O2`:

- `float` math is SSE: about 64,000 arithmetic instructions. x87 only moves `float` return values and arguments, which changes no bits.
- `double` math is x87, about 75 arithmetic instructions in 11 files: `JUTDirectPrint` (debug text), `MathUtil`, `JMATrigonometric` (builds its tables), `BezierRail` and seven with
  one or two each. The library's `sin`, `cos`, `tan` and `acos` are `double` too. These results depend on the x87 precision setting, and a computer that uses
  SSE2 for `double` can round differently. That matters for comparing state hashes between Xbox and host (H04).
- A Pentium III has no fused multiply-add, but ARM Macs do and clang uses it by default. **The host build needs `-ffp-contract=off`**, or it rounds differently (H01, H04).

`JGeometry::subInternal` has `z` the wrong way round in its assembly (second minus first). Nothing calls it, so our `#else` keeps the sensible order.

### Bitfields read as whole words

Metrowerks puts the first bitfield in the *highest* bit. Clang on x86 puts it in the *lowest*. Code that uses only the
field names is fine. Code that mixes names with a mask, a shift or a byte pointer picks a different field.

**Fixed by D07**, except where the table says otherwise. [`src/port/layout_asserts.cpp`](../src/port/layout_asserts.cpp) proves the rows marked
\*, so a change that breaks one fails the build. The others are small enough to read.

| type | read as a whole by | fix |
|---|---|---|
| `RushEndInfo` \* | masks in `PlayerUtil.cpp`, shifts in `MarioActorRush.cpp` | Fields reversed: 3 lines instead of 12 uses |
| `JASChannel::MixConfig` \* | `whole = 0x150` in `JASChannel.cpp` | Fields reversed: the words also come from sequences |
| `Binder::_1EC` \* | byte masks in `LiveActorUtil.cpp` | Fields reversed, with 2 spare bits below them |
| `JAISoundID` \* | Every sound ID is a number, 0xSSGGWWWW, taken apart by name. Not found by the first review | Bytes reversed. Without this no sound starts |
| `Mario` state words | 1 shift, 2 masks | Names used instead: `_37`, `_B`, `mIsUnderwater`. Whole-word copies are fine |
| `J3DModelX::Flags` | `MarioAnimator.cpp`, twice | Name used instead: `_1F` |
| | `J3DModelX.cpp:208` | Tested with `0x80000000 >> i` (D04) |
| `JAUAudibleParam` \* | `calcDoppler`; `getDopplerPower` in the other type of that name | Reads the 16-bit half by name |
| `nw4r::lyt::TextBox` | `mBitsu8 >> 5` in `lyt_textBox.cpp` | Name used instead |
| `JAUSoundAnimationSound` | Loaded from a file | Nothing to do: only `mFlags` with masks is ever used, never the names. Swap it as one `u32` |
| `StarPiece`, `MarioActor::mEffectFlags`, `JAISoundStatus_`, `JAISoundActivity`, `JASTrack`, nw4r's `DrawInfo`, `TexMap`, `BitGXNums` | Nothing but 0 or a copy | Nothing to do |

**Layout rule**: Microsoft's, which is this target's default. `-mno-ms-bitfields` was tried on all 7,759 types in the game's files: only Metrowerks'
`FILE` changes, which we don't use. None of the 388 types that RXDK's main headers bring in changes either. So `cmake/abi_flags.txt` stays as it is.

Same family, bytes instead of bits, also fixed:

- **Colors are bytes r, g, b, a in memory, and 0xRRGGBBAA as a number.** `JUtility::TColor`, `nw4r::ut::Color` and `Color8` \* swap when a number goes in or
  out. `GXColor1u32` must take the number the same way (G05). A color in a file is bytes; layout colors that were declared `u32` are now `GXColor`.
- `MarioEffect.cpp`, `MarioSound.cpp`: a `u32` table entry read as four bytes. `SpinDriverPathDrawer.cpp`: a color built byte by byte.
  `CamTranslatorSpiral.cpp`: two 16-bit times in one table column. `JAUSoundTable.hpp`: the type in the top byte of an offset.
- **Sequences stay big-endian**, as on the disc: \* `JASSeqReader` and `AudMeSeqReader` put numbers together byte by byte. `AudMeSeqReader` already did
  for half of them, operands have no alignment, and swapping them on the PC would mean following every jump. P10 must copy them unchanged.
- `JKRUnitHeap.cpp`: its map of used pieces is written by bytes and searched by words. Without the swap it gave the same piece out twice, and the start stopped
  at the second file that a scene loads while another job runs. Tested in `tests/mem`.
- J3D's materials (G06): a stage's color and alpha words and the four material and ambient colors go out as one GPU command word, put together byte by byte.
- `cmdEnvSet` in `JASSeqParser.cpp` points an oscillator at an envelope inside a sequence, so big-endian, while those from banks are swapped. It now marks the
  oscillator, and `JASOscillator.cpp` reads such points byte by byte (A02).
- `JMapInfo`'s `bool*` getter reads the column's own width \*.
- `J3DJointInitData::mScaleCompensate` is `u8`, not `bool` (D04): files may hold 0xFF, and clang may take any `bool` for 0 or 1.

Read and left for the card that owns the file:

| where | what | who |
|---|---|---|
| `FurShader.cpp:212,269,326` | Read vertex counts and indices out of GX display lists, which converted models don't have | not called any more: `FurCtrl` makes a stream instead (G13) |
| `NormalMapBase.cpp:756,786` | Writes 16-bit texels into a texture. High and low byte trade places on x86 | done: `gxb_texels_tiled`, `gxb_texels_swap_gb` (G13) |
| `MarioActorSpecialDraw.cpp:477,866` | Write the dots of the shade on a wall and of the dark at a game over into 8 x 8 textures, IA4 in GX's tiles, and read them again in the next step | done: `gxb_texels_beside` keeps a copy for the GPU (G13) |

A type read from disc may have a `bool` in it only if the file holds 0 or 1. In `ResTIMG` and `J3DIndInitData` the converters should make sure.

### Undefined behavior that clang uses

| where | what |
|---|---|
| `JGeometry/TVec.hpp:468`, `MapObj/Swinger.cpp:7-8` | Index past the end of a matrix row (`(*mtx)[7]` on `f32[4]`) |
| Everywhere | `reinterpret_cast` between `Vec` and `TVec3f`, and `f32` read as `u32` |
| `MathUtil.cpp` `acosEx` | Float to table index with no NaN check. PowerPC gives index 0, x86 gives `0x80000000` and reads outside the table |
| `JASTrack.cpp:488` | Float to `u32`. PowerPC clamps, x86 does not. Fixed by A02 |
| `J3DGD.cpp`, `J3DGDSetTexLookupMode` | A negative float to `u8`, for a texture's level of detail. Goes through `s32` now, as PowerPC does it (G06) |
| `LayoutManager.cpp`, `LiveActorGroupArray.cpp` | A pointer kept to a name in a block that has ended. Clang reuses the place; the layout's archive had no name. Moved out of the block (G06). A search of Game's `.cpp` files for the same found no others, but it was by pattern: it misses several variables declared at once, and headers |

Suggested flags: `-fno-strict-aliasing -fwrapv -fno-delete-null-pointer-checks`. **Never `-ffast-math`**: `MR::isNan`,
`setNan` and `isNearZero` are used for real decisions.

`MR::vecBlendSphere` (`MathUtil.cpp:1251`, matches) returns false **without writing its output** when the two directions are
exactly opposite. Two callers below ignore that. The cheapest guard is to write the first input to the output before returning false.

## The 30 read by hand

Chosen by how likely a bug is (matches nowhere, large, regional code) times how much play depends on it. Each was
read once in full, by Claude, against the source only. `Game/` and `JSystem/` paths are under `third_party/petari/src`.

### Player

**Player/MarioActor.cpp** (27,488 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 2215 | Proven. Tests 2D mode as bit 8 of a state word | Reads another flag on x86 | Fixed: `mMovementStates._37` |
| 1864-1886 | Suspicion. The first-time help switch orders modes 1 to 7 as Bee, Boo, Spring, Fire, Ice, Flying, Rainbow. The enum and the switch at 1807 say 4, 6, 5, 2, 3, 7, 1 | Wrong help text on the first power-up | Get a Bee Mushroom on a new save and read the text |
| 2257-2274 | Proven. `vec5` is not set when the cross product is zero, then used as a rotation axis | NaN pose in Bee form at a rare angle. The angle is 0, so any unit vector is safe | Start it as the up vector |
| 1594-1604 | Suspicion. Loops until health equals the maximum, but the step functions can return early | Hang if max life changes while invincible | Cap the loop |
| 2317-2320 | Suspicion. Friction uses "Stop" by default and "Move" when standing still | Slides too much or too little | Compare stopping distance with the game |
| 1389-1411 | Proven. `case` jumps over an initialized variable | Clang stops with an error | Add braces |

**Player/Mario.cpp** (23,320 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 1184-1199 | Proven. `blendedFront` stays unset when `vecBlendSphere` returns false | Mario faces a random direction, or NaN, when front is parallel to head and the target is exactly opposite | Guard above |
| 2193-2194 | Suspicion. The sink offset is assigned twice, the first value is lost | Sinking depth in sand or swamp. One line may be `+=` | Sink on a slope and compare |
| 2037 | Suspicion. `isStatusActive(Climb)` result is thrown away | A lost condition while climbing | Watch climbing |
| constructor | Suspicion. A text search finds no first write for `_500`, `mRelativeWallPos`, `_980`, `_55C`, `_560`, `_978` | Heap memory is not zero. `MarioCollision.cpp:461`, `MarioEnforce.cpp:299` and `MarioState.cpp:157` read some of them | Zero the object before construction |

**Player/MarioSwim.cpp** (34,892 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 1931-1932 | Suspicion. With only the head in water, the surface normal and position come from the body's empty record; depth uses the head's | Splash at the world origin, buoyancy along world Y | Use `headWaterInfo`. Test on a water sphere, upside down |
| 2827-2829 | Proven dead. `headAngle <= 2.618` and then `>= 2 * PI` | A wall-turn case never runs | Limit is probably smaller. Swim into walls at many angles |
| 2176-2190 | Proven dead. The same timers are checked twice, so the missed-spin path never runs | Spin timing under water | Mash spin and compare |
| 1954-1959 | Suspicion. Both branches choose "slide" | One is probably "jump" when leaving water | Leave a pool at a steep edge |
| 930 | Suspicion. Stick pitch only applies while the action lock timer is not 0 | May be inverted | Pitch control right after a stroke |

The names `mSurfacePos` and `mSurfaceNorm` in this class are swapped everywhere, consistently. It is not a bug, but don't trust them.

**Player/MarioMove.cpp** (10,792 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 622 | Proven. `vec2` is unset when drift and facing are exactly opposite, then becomes the velocity. Lines 547 and 578 do check | Random launch on ice | Guard above, or copy the check |
| 890 | Suspicion. Dot product result thrown away | Lost condition | None yet |

**Player/MarioWalk.cpp** (8,860 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 586-610 | Proven. `_730` is used before the null check at 610 | Clang may delete the check. Null here crashes under a low ceiling | Null-check flag above, and check first |
| 393 | Proven. `fastSqrtf` can get a negative number | NaN speed with a plain square root | Keep the "return the input" rule |

**Player/MarioWall.cpp** (9,328 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 505-511 | Proven dead. Side 1 is changed to 0 just before the switch, so `case 1` never runs | No slow slide when holding toward the wall | Time a wall slide, stick in and stick neutral |
| 154 | Suspicion. Dot product result thrown away | Lost condition | None yet |

**Player/MarioModule.cpp** (4,576 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 392-399 | Suspicion. Strengths 1 and 2 both call the weak shake | One is probably another strength | Compare shakes |
| 251-259 | Proven. If the transform list is null, writes to a small address | Crash, where the Wii wrote harmlessly to low memory | Return early |

**Player/MarioStep.cpp** (1,944 bytes): lines 81 and 86, suspicion. A dot product, never above 1, is compared with angles in radians.
The second test is always true, and the dot product is then used as the rotation angle. Test: walk along low steps at a slant.

**Player/MarioActorGravity.cpp** (4,680 bytes): lines 351-372, suspicion. `checkBeeCeilStick` returns false even after it starts
the ceiling walk; its siblings return true. Test: Bee Mario on a honeycomb ceiling.

**Player/MarioDamage.cpp** (12,756 bytes): read, nothing found.

**Player/MarioActorSensor.cpp** (4,312 bytes): read, nothing found. It compares Shift-JIS names, so source encoding matters.

**Player/MarioStick.cpp** (2,140 bytes): read, nothing found.

### Collision, gravity, math

**Map/KCollision.cpp** (11,120 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 47-54, 91 | Proven. Offsets become pointers in place, and "done already" is the top bit of the first word. Wii pointers have it. Xbox pointers have it only in contiguous memory | The second object that shares a file adds the base again | Fixed by D07: the prep tool sets bit 0 of the first offset, and a word without it is a pointer |
| 566-770 | Suspicion. In "collect all" mode the best distance resets per cell, and one triangle can be listed twice | The returned triangle may not be the nearest | Test a long ray through several cells |
| 1293 | Suspicion. The third edge test compares with 0, not with the triangle height | Wrong edge number, so a wrong slide direction at one edge | Host test with one triangle |
| 1422-1443 | Proven. Shifts by -1 before the special case for tiny files | Undefined, though the result is replaced | Check first, then shift |

The file is big-endian and holds 16-bit lists after a 32-bit tree, so prep must swap each part by its own size.

**Gravity/CubeGravity.cpp** (3,236 bytes): read, nothing found. The odd edge test is commented in Petari and harmless.

**Util/MtxUtil.cpp** (9,528 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 867-869 | Suspicion. Rotation order 4 uses Z twice and never Y | Only orders 0 and 5 are called today, so nothing breaks yet | Third should be Y |
| 837-880 | Proven. No default, so an order above 5 uses unset pointers | Same: not reached today | Add a default |
| 42-55 | Proven. Degrees cast straight to `s16` | Undefined for angles past 180, where the game relies on wrapping | Cast to `s32` first |

**Util/LiveActorUtil.cpp** (27,948 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 1167-1170, 2405, 2409 | Proven. Binder flags by byte mask | See bitfields above | Fixed there |
| 1102 | Suspicion. The Bva branch of `setAllAnimFrameAtEnd` sets the Brk frame | Wrong animation moves, or a null control if there is no Brk | `setBvaFrame` |
| 1018-1019 | Suspicion. `tryStartBckAndBtp` starts the Btp named after the Bck | Wrong or missing texture animation when the names differ | Use `pBtpName` |

**Map/BezierRail.cpp** (4,496 bytes): read, nothing found. A rail with one point would read before its array, which looks original.

### Camera

**Camera/CameraDirector.cpp** (9,156 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 741-742 | Suspicion. Removing the last queued event clears the whole queue, not one entry | The other event camera never ends, so the camera sticks | `mEventNum--` |
| 361-367 | Proven. No limit on a queue of 2 | A third request overwrites the count behind it | Assert in debug |

**Camera/CameraHeightArrange.cpp** (4,828 bytes): nothing that is clearly wrong. Suspicion at 366-377: `chase` works out an eased
rate, then uses it only to reset a timer. If vertical camera follow feels abrupt, look here.

### Heap, disc, scenes, save

**JKernel/JKRHeap.cpp** (2,460 bytes): line 77, proven. `initArena` reads Wii boot info at physical address 0. Fixed by S03: it takes the
arena as it is.
`copyMemory` rounds the size up to 4, so buffers need the slack.

**JKernel/JKRDvdRipper.cpp** (3,112 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 237 | Proven. `isErrorRetry` without `()`; line 263 has it | Endless loop on a bad read instead of an error | Done in D05 |
| 285 | Proven. Yaz0 length read as big-endian | Garbage size | Swap, or ship files unpacked |
| 84-88 | Suspicion. Goes on with a null buffer if a temporary allocation fails and the caller owns the target | Crash when memory is short | Return null |

**File loading**, read and changed by S06. All proven, from the source alone:

| place | what | done |
|---|---|---|
| `FileHolder.cpp`, `waitReadDone` | One message for each file. A second thread that waits for the same file waits for ever | The first one sends it on |
| `FileLoader.cpp`, `addRequest` | No limit on the list of 320 requests | Stops with a message |
| `FileLoader.cpp`, `removeHolderIfIsEqualHeap` | A scene's heap could go while a file was still being read into it | Gives the loads up and waits for them first |
| `JKRArchivePri.cpp`, `findIdResource` | Uses the ID as an index without looking at the number of entries | Checks it |
| `JKRMemArchive.cpp`, `fetchResource` | Hands a compressed file to `JKRDecomp`'s thread, whose `decodeSZS` reads its size big-endian and believes every number in the file | `gxbUnpackFile` (`src/sdk/dvd/load.cpp`) unpacks it on the calling thread and stays inside both files. Only sequences are compressed |
| `LayoutHolder.cpp:160,183`, `ResourceHolder.cpp:133,155` | `sprintf` and `snprintf` with a null pointer for `%s`. Metrowerks prints nothing, RXDK `(null)`, so no file is found | The game gets `gxb_snprintf` and its relatives (`src/sdk/clib.cpp`), which make null strings empty first |

**System/GameSystemSceneController.cpp** (5,372 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 326-341 | Suspicion. "Wait for draw done" waits for nothing itself | The GPU may still read the old scene when `destroyScene` frees it on another thread | Wait for the GPU before 141 |
| 117 | Fact, not a bug: the file cache heap is `0x1040400` bytes, 17 MB | A quarter of our memory | Memory budget |
| 144-146 | USA deletes the scene before clearing the pointer | Fine while only the Normal state uses it | None |

**System/GameSequenceProgress.cpp**: changed by H08, in developer builds only. `requestGalaxyMove`, through which every change of scene goes, first
asks the list of stages (`src/port/stage_list.h`): a stage that came from it goes back to it, whether by a miss, a star, the end of the lives or the pause
menu. After a reset the game goes on to the title as always. Nothing wrong was found in the file.

**System/GameDataFunction.cpp** (5,104 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 147-152 | Proven. `restoreGalaxyCometStatus` never writes `pPastSecond`, and `GalaxyCometScheduler.cpp:339-342` uses it | Comet timer starts from whatever is on the stack | Start the struct at 0 |
| 490 | Suspicion. `i <` where the loop at 510 has `i <=` | Debug "complete save" only | None |

**System/NANDErrorSequence.cpp**, **System/SaveDataHandleSequence.cpp**: both match the disc. Changed by S07 on purpose:

| what | on the Wii | now |
|---|---|---|
| `NANDErrorSequence::exeErrorToFreeze` | Proven: `for (;;)` with the message on the screen, and the menu can't be reached | "Try again?". No leads to "go on without saving?" |
| Errors that lead to the Wii menu | A key, then out of the game | The same question. Only a full drive offers to quit |
| `SaveDataHandleSequence::exePreLoad`, `exePreLoadDone` | After an error the game goes on without having loaded | "Try again" and "delete" load again |
| A save that fails | Out of the game, or no saving until the next start | Try again, or skip this one. The next is tried as usual |
| Texts | `NAND_*`, `System_Save01`, `04`, `05` from the disc, about the Wii | `src/sdk/nand/text.cpp`, in the disc's three languages |

**Util/SystemUtil.cpp** (`waitEndChangeArchivePlayer`), **Scene/GameScene.cpp** (`init`): the empty loops that wait for Luigi's files and for the stage's
sounds sleep until the next blank between two looks. Why: [threads.md](threads.md), "Different from the Wii".

**System/GameDataGalaxyStorage.cpp** (2,624 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 184 | Proven. Uses the looked-up pointer without a null check | A damaged save crashes the game. The other fields are checked | Return the error code |
| 141, 153 | Proven. An unknown galaxy name indexes entry -1 | Crash on a bad name | Assert in debug |

Numbers are written in native order. That is fine for our own saves, and rules out reading Wii ones.

### Pointer

**Screen/StarPointerDirector.cpp** (3,472 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| none | Proven. `forceOutsideScreenEdge` is declared at `StarPointerDirector.hpp:86` and called at `StarPointerController.cpp:134`, USA path only | Link error. It is 508 bytes on the disc | Done in D05, after Nebula: moves the point to 20 pixels outside the edge, along its travel |
| 17, 44 | Proven. `_18` is read before anything sets it | A counter starts at random | Set to 0 |
| 52 | Proven. The projection is used before the first draw fills it | Garbage pointer position on the first frame | Zero it |
| 161-169 | `GXPeekZ` per pointer per frame | No cheap depth read on Xbox | Replace with a ray test |

**Util/StarPointerUtil.cpp** (11,064 bytes): read, nothing found. It matches on Korea. Its 8 functions that differ on USA all go through
`isInScreen`, which has a USA version in `StarPointerController.hpp:37`.

### Animation

**Animation/XanimeCore.cpp** (9,040 bytes): no logic problem found. It casts `Vec` to `TVec3f` in every blend, so it needs
`-fno-strict-aliasing`. Scales use the `fres` estimate on Wii and a real division here, so tiny differences are expected.

### Sound

**JAudio2/JASTrack.cpp** (10,128 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 488-496 | Proven. A zero tempo or timebase makes infinity, then `u32`. PowerPC gives the largest number, x86 something else | A held note ends at once, or the other way round | Fixed by A02: clamped |

**JAudio2/JASChannel.cpp** (5,020 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 23-28, 232-247, 363-450 | Proven. `MixConfig` bit order | All sound routing | Fixed, see bitfields above |
| 370-404 | Proven. `scale` is unset for pan mode 4 | Random volume, and clang may assume it never happens | Fixed by A02: starts at 1.0 |

**AudioLib/AudSystem.cpp** (16,236 bytes)

| line | what | why it matters | fix or test |
|---|---|---|---|
| 112-137 | Proven. `maxSeqDataSize` is unset if the sequence archive is missing | Random heap use, only with a broken pack | Fixed by A02: starts at 0 |
| 389 | Suspicion. A dummy statement marks a branch Petari has not solved | Timer beeps may play or mute at the wrong volume set | Listen to a timed race |

## Dividing whole numbers by 0

The PowerPC goes on: the quotient is 0, or -1 for a signed number below 0, and the remainder, which it computes from that, is the number itself.
0x80000000 / -1 is the same: -1, remainder 0x7FFFFFFF. x86 raises an exception. `divided_as_the_wii()` in `src/hw/crash.cpp` (S09) answers it: it
decodes the `div` or `idiv`, puts the Wii's numbers into the registers and goes on behind it. It costs nothing until it happens.

- **Only for the game's code**, by address: between `gxb_game_ctors_first` and `gxb_game_ctors_last`. ThinLTO keeps each file's functions together,
  and `tools/check_link.py` fails the build if one of Petari's is outside or one of ours inside. What the compiler inlined counts as part of the
  function it is in. Our own code still stops.
- **Still a crash:** divisions of 64-bit numbers (in library code: `JUTException` and one 60 Hz window use them), and every form the decoder doesn't know.
- **The log** has `[divide] whole number divided by 0 at 0022d395. Going on as the Wii does`, once for each of the first 8 places; `tools/sym.py`
  adds the function. A crash or hang report has the count.

**What the compiler may do before that.** To clang a division by 0 can't happen, so after `a / n` it removes a later `if (n == 0)`, and if one path
sets `n` to 0, it takes that path for impossible. No flag turns this off; only the sanitizer's test before each division does. In the
game's code it does no harm today: each file with a divisor that isn't a constant was compiled as it is and with the divisor hidden from the
compiler. Three functions had another number of branches (`MogucchiHill::createPieces`, `J3DModelLoader::readVertex`,
`AudMeTrack::setBaseNoteFromChord`), and in those no test was missing, only arranged differently. That comparison was made file by file, not after inlining across
files. Where a divisor of 0 is normal, as in the particles, `gxb_divide` and `gxb_modulo` are the safe way.

**Where a file or a level can make the divisor 0.** Read from the 110 lines that divide by a variable. None was seen with the game's own files, which
we haven't tried. All of them now go on as on the Wii.

| place | divisor | 0 when |
|---|---|---|
| `TicoEat::exeEatNow` (`TicoComet.cpp:174`) | `100 / _194`, then the step by that | a shop's Luma wants more than 100 Star Bits (argument 0 of `TicoShop`) |
| `RockCreator.cpp:35`, `AirBubbleGenerator.cpp:54`, `BigBubbleGenerator.cpp:128` | time between two of them | argument 1, 0 and 0 of the object is 0 |
| `FireBar.cpp:184`, `227`, `252` | `mStickCount` | argument 7 is 0 |
| `FireBar.cpp:238`, `FlipPanel.cpp:76`, `107`, `182`, `SmallStone.cpp:436`, `ReturnDemoRailMove.cpp:12`, `ScenarioStarter.cpp:303`, `Hanachan.cpp:394`, `433`, `629` | length of an animation | it has no frames (`Hanachan`: one) |
| `OceanRing.cpp:431`, `438` | points of the ring - 1 | a closed rail shorter than one interval |
| `RailRider.cpp:283`, `BezierRail.cpp:45` | points of a rail | a closed rail without points |
| `CustomTagProcessor.cpp:725` | letters under a ruby | the message's tag says 0 |
| `ut_ResFontBase.cpp:196` to `200` | cells of a font's sheet | the font says 0 rows or lines |
| `JAUSoundAnimator.cpp:159` | `mRepeatInterval` | a sound animation repeats every 0 steps |
| `JPABaseShape.cpp`, 4 functions for texture numbers | `getTexAnmKeyNum()` | an effect animates its texture without keys |
| `JKRUnitHeap.cpp:300`, `Overwrite.cpp:73` | `mUnitSize` | a heap that was never made |

## Seen outside the 30

- `MapObj/Sandstorm.cpp:232` and `MapObj/MapPartsRailPosture.cpp:63` name a member function without `()`. Clang rejects both. Petari notes that
  the original game really does this in Sandstorm, where the test is always true. Write `true`, don't add the call.

### Pointers that look like numbers

Settled by S03. The rule on the Xbox is in `include/gxb/mem.h`: pointers into the game's heaps have the top bit set, as on the Wii;
pointers to statics and stacks don't look like the Wii's. `python3 tests/mem/find_pointer_numbers.py` searches the whole game for
address constants, address macros and pointers cast to signed numbers: 97 places in 44 files after the patches. With `--check` it fails on
new ones, and so does `tests/mem/test_mem.py`. Read in the code, not run on a console.

| place | what it does | verdict |
|---|---|---|
| `JKRHeap.cpp:77` | read the Wii's boot info at address 0 | Fixed by a patch |
| `lyt_texMap.cpp:73` | converts a TPL's offsets unless the pointer is already an address | Fixed: always calls the port's `TPLBind`, which knows a bound file (G07) |
| `os.h`, `OSCachedToPhysical` and its 3 relatives | add or drop `0x80000000` and `0xC0000000` | Fixed: defined with `gxb_gpu_address()` and `gxb_gpu_cached()` |
| `KCollision.cpp:91` | "already set up" from the top bit | Fixed by D07 |
| `DrawSyncManager.cpp:81` | a FIFO pointer is an address if the top bit is set | Safe if `GXGetFifoPtrs` returns contiguous addresses or null (G05) |
| `Overwrite.cpp:1055,1060` | which side of an ARAM copy is main memory | Safe: ARAM addresses are offsets below `0x00320000` (`src/sdk/ax/aram.cpp`) |
| `JASBasicWaveBank.cpp`, `JASSimpleWaveBank.cpp` | ARAM address 0 means "not loaded" | Safe: the first 16 KB are reserved |
| `J3DMaterial.hpp:56` | an animation pointer is real if below `0xC0000000` | Safe: they come from the heaps |
| `J3DGD.cpp:342,357` | physical address for a display list | Safe for heap memory: textures' records and palettes |
| `StageDataHolder.cpp:333,652` | compares addresses | Safe: unsigned |
| `dsptask.cpp:254,257` | addresses for the Wii's sound chip | Taken out of the build by A02 |
| `JUTException.cpp`, `db_assert.cpp`, `nw4r/db/assert.h` | is this a Wii address? For crash text only | Harmless. S01 replaces the crash screen; nw4r's asserts are off |
| casts to a signed number: `JSUMemoryStream`, `JSupport.hpp`, `J3DAnmLoader`, `JASBNKParser`, `SpkTable`, `AudMePlayer`, `ut_ResFont`, `JKRAramArchive`, `JKRDecomp`, `JKRMemArchive`, `JKRDvdFile`, `JASAudioThread`, `CameraManGame`, `CameraUtil` | add, align, store, or compare for equality | Safe: none compares for less or greater |
| all others | flags, colors, bit masks | Not addresses |

### Vectors without a value

Read in the code (M01), none seen in a run for certain. Each of these hands a local vector without a value to a function that leaves it alone when it
finds nothing, and doesn't look at the result. What lies on the stack is then used. The Wii has the same gap with other leftovers: its
addresses, `80xxxxxx`, are close to 0 as a float; those of our stacks, `d0xxxxxx`, are about -10^10. `getFirstPoly*`, `findNamePos` and
`checkHitSemilinePlane` are such functions. `calcGravityVector*`, `calcScreenPosition` and `getJMapInfoArg*WithInit` always write.

| place | vector | when, and what comes of it | state |
|---|---|---|---|
| `NPC/DemoRabbit.cpp:151` | `normal` | no ground within 10 under the rabbit: becomes its velocity | Patched: it keeps its velocity and falls |
| `MapObj/LavaGalaxyParts.cpp:26` | `groundVec` | no ground: the height of a model's matrix | Open |
| `Util/MapUtil.cpp`, `calcMapGroundUpper` | `hit.mHitPos` | the object's own collision isn't hit: the start of the next line, for the row above | Open |
| `Enemy/RingBeam.cpp:250` | `temp2` | the beam meets nothing: the place of an effect | Open |
| `Util/StarPointerUtil.cpp:576` | `forceIntersectPos` | the plane is behind the camera: a place for the pointer | Open |
| `Boss/KoopaSequencerVs1.cpp:139`, `Vs2.cpp:117`, `Demo/GrandStarReturnDemoStarter.cpp:116`, `Enemy/StinkBugParent.cpp:327,468`, `Util/ObjUtil.cpp:946` | a named place | the stage doesn't have it | Open, not expected |
| `MapObj/MeteorStrike.cpp:126` | `movedPos` | it starts later than its path is long | Open, not expected |

**The hang behind this search.** Once, on the owner's console (program 9c91fe6), the game stopped on the first planet after the castle: an actor's
velocity was so high that `Binder`, which looks for collisions every 35 units, would have been busy for minutes. The program after it (b1e61fe) went
through the same place without the hang and without a high velocity in its log. What changed there in between is mainly the rabbit's `normal`. That
is a strong hint and no proof: the hang never came on the made-up console. Three things guard against the rest of its kind:

- **Local variables of up to 16 bytes start as 0** in the game's own code (`-ftrivial-auto-var-init=zero`, `cmake/petari.cmake`): 60 KB more program, 0.4% more
  work. For all sizes it is 108 KB and 0.2%.
- **An actor with a velocity over 350,000 in one step stays where it is, and its velocity becomes 0** (`LiveActor::updateBinder`); `Binder` doesn't take
  such a movement from anybody else either. The log says so: `[bind]`. That is 10,000 steps of `Binder`. The most seen in play is 38. Over 7.5e10 the
  number of steps doesn't fit into a word on the Wii either, and nothing moves.
- **[check_stack.py and check_heap.py](testing.md)** play a stage with other things left on the stack and in the heaps, and compare.

A script found the calls of functions that return `bool` and are declared in a header. Functions that return nothing, those local to one
file and members without a value weren't looked at.

### Sound (A02)

The lowest layer of JAudio2 now ends in `include/gxb/game_audio.h`, and the Wii's DSP code (`dsptask`, `dspproc`, `osdsp`, `osdsp_task`) isn't compiled. What was changed above it:

| file | what | why |
|---|---|---|
| `JASDSPInterface` | Boot, render, master volume and waves go to `src/sdk/ax/voices.cpp`. The channel's bus volumes are declared as the array they are, 8 rows and not 1. A filter number of 12 or more is 0 | The mixer is the sound chip. The old declaration was read past its end |
| `JASAiCtrl` | No mixing in memory. A movie has voices of its own (`src/sdk/thp/sound.cpp`) | There is no buffer to mix into |
| `JASAudioThread` | A round does all steps that are due by the clock | The Wii's was woken by the DAC |
| `JASWSParser`, `JASBNKParser` | A bank or wave table is checked before it is read | A damaged pack must end in an error |
| `JASSeqCtrl`, `JASSeqParser` | Every read checks that the address is in memory. Unknown commands, numbers of things that don't exist, and 16,384 commands without a wait end the track, with a line in the log | The same |
| `JASSeqParser::readReg` | Proven: the loop count was read through another array, with an index far outside it. It is now read by name | Undefined |
| `JASSeqParser::cmdReg` | A shift of 32 or more gives 0. A random number below 0 values is 0 | PowerPC does the first, x86 takes the count modulo 32. x86 stops at a division by 0 |
| `JASSeqParser::cmdPrintf` | Proven: five or more numbers were written past an array of 4 | Stack |
| `JASTrack::setIIR` | Proven: copied 8 numbers out of an array of 4 | Found by the address sanitizer |
| `JASOscillator` | Points out of a sequence are big-endian. A table without an end stops after a limit | See above |
| `JASAramStream` | Not compiled. `src/sdk/ax/stream.cpp` has the class, written anew (A03) | [audio.md](audio.md#streams-a03) |
| `AudBgm`: `isPreparedPlay` | Music that isn't there any more counts as ready | The title and the staff roll waited forever for music that couldn't be read |
| `JASWaveArcLoader`, `JASBasicWaveBank`, `JASSimpleWaveBank`, `JAUSectionHeap` | Loading a file of waves tells `src/sdk/ax/waves.cpp` that it can be asked for, and is done at once. `isWaveLoaded` asks there. A file lists its waves in two new functions. A file that can't be read counts as loaded | [audio.md](audio.md#samples-of-a-scene-a04). The game waited forever for a file that couldn't be read |
| `JAISeqMgr`, `JAISeMgr`, `AudMePlayer` | The player's volume is multiplied in where the game mixes. Streams have it in `stream.cpp` | The settings |
| `OverwriteJAudio` | Proven: a note from a bank that isn't there looks at address 0. Now there's no sound and the track goes on, which is what the Wii did in effect. A line per missing bank. A wave file without room is logged | x86 has no memory at 0 |
| `AudParams` | 48 MB of addresses for samples, which aren't memory. 20 blocks for a stream, not 36 | `waves.cpp` has a cache behind them. A hard disk needs less |
| `AudEffector` | No effect lines in the game's memory: 81,920 bytes less. Every reader checks for null | `src/sdk/ax/reverb.cpp` has them (A05) |
| `AudSystem`, `AudChordInfo`, `SpkData`, `SpkSound` | The phrases, their names, the chords, the remixes and the Remote's waves are checked before they are used. A damaged table counts as missing | A damaged pack must not stop the game (A05) |
| `AudMeSeqCtrl`, `AudMeSeqParser` | A phrase that doesn't wait in 16,384 commands, leaves its file or has an unknown command stops | The same |
| `AudMeTrack` | Proven: a random number below 0 values divided by 0. A scale beyond the table of 12, a missing second part and a range of notes without an end are caught | PowerPC goes on after a division by 0, x86 stops |
| `SoundUtil`, `startRemixSound` | A note number outside the melody plays nothing | It read past the notes |
| `SpkSpeakerCtrl` | No alarm: the audio thread asks for the samples. Pads that were there before the sound are connected at once | `src/sdk/ax/remote.cpp` |
| `AudRemixMgr`, `AudSystem` | Counts start at 0 | They were unset without their archive |
| `AudSoundNameConverter`, `AudWrap` | A kind of sound that the archive has none of isn't found, and music that isn't found doesn't start | The table of places was unset, and -1 was looked up as music |
| `AudSoundNameConverter::getSoundID` | A name of no known kind (`SE_XX_…`, or none of the four others) gives -1, "not found" | Its kind is -1, and the place to start was read from in front of the table (O14) |
| `SoundUtil`, `getRemixMelodyNoteNum` | The real number of notes. Without sound data 1 | `NoteFairy` divides by it. The player would collect one note where there were several |
| `AudSystemWrapper` | If one of the six sound files is missing, it says which, and nothing waits for the sound | A pack without sound still starts |

### Models

Patched by G06, in J3D: `J3DModelLoader`, `J3DShapeFactory`, `J3DShape`, `J3DShapeMtx` and `J3DShapeDraw` work from the converted mesh (renderer.md, "3D: J3D models"). `J3DGD`'s matrix
calls go straight to GX, not through the FIFO. The loaders check a file first. Code outside J3D that takes vertices or lists from a model has to change with its card. `FurCtrl`
and `NormalMapBase::drawShape`, which loads up to 16 matrices with calls that reach 10, are done (G13). `KirairaChain`, `PlantLeaf`, `SimpleJ3DModelDrawer` and
`ShadowVolumeFlatModel` load matrices by hand and draw a shape's first batch: they stop with the model's name if it has more.

### Particles

Patched by G09. The drawing half of `JPABaseShape`, `JPAExtraShape` and `JPAChildShape` no longer runs: `JPAResource::drawP` and `drawC` call `gxb_draw_particles`
([renderer.md](renderer.md), "Particles: JParticle"), and `JPAResource` makes no lists of functions for drawing. The loader checks the file first.

- `JPABaseShape::makeColorTable` tests the index before it reads a key.
- Divisions by a number of the file or by a count that can be 0 go through `gxb_divide` and `gxb_modulo` (`JPAMath.hpp`): the Wii goes on with 0 (-1 below zero), x86 raises an exception.
  Volume emitters did it with whole files: a sphere's first point divides by 0.
- A particle whose place isn't a number, after a force divided by 0, isn't drawn.
- `mBaseAxis` changes when a particle is drawn, not when it moves. Kept, so two steps in a picture turn it once.
- The callbacks for drawing one particle aren't called. Nothing in Petari overrides them.

### Effects over the whole picture

Patched by G10: `BloomEffect`, `BloomEffectSimple` and `DepthOfFieldBlur` hand their drawing to `include/gxb/post.h`; `ScreenBlurEffect` takes a picture of what is far
instead of a copy of depth, and fades by the game's steps. Settings and fades are the game's.

### Shadows

Patched by G12: `ShadowVolumeDrawer::draw` and `MarioActor::drawSilhouette` say when their draws mean the stencil, `MR::fillSilhouetteColor` darkens by it without a
copy, and `FallOutFieldDraw` says that alpha is 0 when it is done. The order of draws is unchanged.

### Water

Patched by G11: `OceanBowl`, `OceanBowlBloomDrawer`, `OceanSphere`, `OceanSpherePoint`, `OceanRingDrawer`, `OceanRingPipeInside`, `OceanRingPipeOutside`, `WaterRoad`, `WhirlPool`,
`WhirlPoolAccelerator` and `MarineSnow` write their points into the vertex ring once and draw them by a list of indices (`include/gxb/water.h`). How the water moves, and its
materials, are the game's. `OceanSphere` no longer makes display lists. The far parts of an ocean ring move too.

### Layouts and text

Patched by G07. `TexMap::ReplaceImage` always calls `TPLBind`. `Layout::Build`, `AnimResource::Set` and `ResFont::SetResource` have the file
checked first. `CharWriter` hands its glyphs to `gxb_glyph`, and the text writer flushes them. Nothing is laid out differently; see [renderer.md](renderer.md).

Left alone: `TextWriterBase::CalcLineRectImpl` fetches the character after the last one before it looks for the end. It doesn't use it.

### Movies

Patched by G15 ([audio.md](audio.md#movies-g15)).

| file | what | why |
|---|---|---|
| `THPSimplePlayerWrapper` | Not compiled. `src/sdk/thp/game.cpp` has the class, written anew | Its decoder is the Wii's hardware and SDK, and it trusts the sizes in the file |
| `MoviePlayerSimple` | A movie that isn't there, doesn't open or breaks off counts as over. The buffer is kept while the drive still writes into it, and is given back before the next movie or at the end. Its heap is in the scene's part of MEM2 | The Wii panicked or waited forever, and stopping waited for the drive. 1.7 MB don't fit beside the scene's objects in MEM1 |
| `MoviePlayingSequence` | Subtitles and rumble go through every picture number since the last step, once each. A movie that can't be played goes on to the wipe and the end | They were compared with the number that is shown, and a number that is left out was missed |

### The port's options

Patched by U04 ([controls-and-ui.md](controls-and-ui.md#the-games-look-u04)); `StarPiece` by I05 ([there](controls-and-ui.md#the-right-stick-as-the-camera-i05)).

| file | what | why |
|---|---|---|
| `GameSystem` | `draw()` ends with the options. While they are open, no star pointer is drawn, and the picture isn't kept for the screen saver | They are drawn by the game's code, over all it draws |
| `LayoutManager` | `draw()` leaves out question windows, information windows and speech balloons while the options are open | One that was fading would stand still half way |
| `PauseMenu` | One more button, with calls beside those of its own two. While it is pressed, its own aren't asked. While the options are open, the menu isn't drawn | The row "Port Options" |
| `TitleSequenceProduct`, `FileSelector` | The layout "Press A and B" draws one more button and asks it first. The file select lends its question window | "Port Options" on the title screen. The logo comes without the notice of rights below it |
| `StarPiece::tryGotJudge` | A star bit near Mario counts as pointed at (`gxb_star_bit_near`) | The row "Auto-grab bits". Off, nothing changes |

### Mistakes of the decompilation or of the port that showed in play

| file | what | why |
|---|---|---|
| `MarioActor` | The second list of transformations, for the messages at the first time, has the numbers of the first one: 1 invincible, 2 fire, 3 ice, 4 bee, 5 spring, 6 boo, 7 flying | It was off, so Bee Mario was told how to throw fireballs, and the fire music started when that message was over |
| `nw4r::lyt::Window::DrawContent` | A window that mirrors a texture whose sides aren't powers of two is drawn as two halves | The GPU can't mirror such a texture. The Bowser that closes over a lost life was half a Bowser |

## What clang says

From a tool, not a read. A scratch copy of all 508 game and engine objects went through Apple clang 21, i686 target, syntax only, with stand-in headers.
495 needed no source change. 13 did:

- `case` jumps over an initialized variable: `MarioWarp.cpp:555,566`, `MarioActor.cpp:1389-1411`, `XanimeResource.cpp:236`.
- Function named without a call: `Sandstorm.cpp:232`, `MapPartsRailPosture.cpp:63`.
- Address of a temporary: `MorphItemObjNeo.hpp:161,181,202`.
- Stricter C++ rules: `MarioWarp.cpp:14`, `LayoutUtil.cpp:32,220`, `ResourceHolderManager.cpp:89,94`, `Overwrite.cpp:171`, `GameSystem.cpp:48`,
  `GalaxyMapController.cpp:107`, `IntermissionScene.cpp:31`, `NPCActor.cpp:431`, `MapPartsBreaker.cpp:58`, `JMATrigonometric.cpp`, `J3DTevs.cpp`.

"May be used uninitialized", worth a look when that object acts up:

- Game: `Dodoryu.cpp:812,833`, `LavaStrangeRock.cpp:138`, `NormalMapBase.cpp:430,880`, `Rock.cpp:606`, `Shellfish.cpp:317`, `SpiderThread.cpp:237`,
  `StarPieceMother.cpp:148`, `TreasureBoxCracked.cpp:358`, `J3DModelX.cpp:245`, `MarioActorParts.cpp:184`, `MarioEffect.cpp:467`, `MarioSwim.cpp:1026`,
  `StaffRoll.cpp:209,445`, `FurShader.cpp:84,92,176`, `ModelUtil.cpp:29,440`, `MtxUtil.cpp:878`.
- JSystem: `JASAramStream.cpp:665`, `JASChannel.cpp:397`, `JKRCompArchive.cpp:185`, `JKRDecomp.cpp:145,218`, `JKRDvdAramRipper.cpp:131`.

`&` inside `|` without brackets, so the order may not be what was meant: `SpinDriverPathStorage.cpp:53,138`, `ModelUtil.cpp:20`.
Deletes through a class with no virtual destructor: `MarioActor.cpp:296`, `JAISeMgr.cpp:44`.

## Limits

- No original binary, no console, and no build with our own compiler. Nothing here has been seen to fail in play.
- The scripted notes read text only. They cannot tell a wrong function from a right one that merely compiles differently.
- "Same size" means the same number of bytes per function. A wrong constant or operand order would not show.

## Every object, from the script

**Nobody has read an object because it is in this table.** `tools/nonmatching.py` wrote every note from `configure.py`, the symbol lists and
a text search. `python3 tools/nonmatching.py write` rebuilds it after Petari's pin moves; `check` fails when it is out of date.

| risk word | rule |
|---|---|
| look | A function has no body or far less source than machine code, or its size differs by region with no switch in the .cpp, or it is large and has TODOs |
| unknown | Matches on no version, and no signal either way |
| low | Matches on the Korean disc |
| replaced | Wii SDK or Metrowerks runtime. Our own layer or a stub takes its place |
| irrelevant | Library we drop from the build |

The script reads the sources with our patches in. "No body found" and "much less source" for `PowerStarList`, `MiiSelect`,
`MiiFacePartsHolder`, `KinopioAstro`, `FileSelector`, `GameSequenceFunction` and `HomeButtonMenuWrapper` are code that card D09 cut on
purpose ("Wii parts the game no longer has" in `controls-and-ui.md`), not something Petari lacks.

<!-- nonmatching.py: begin -->
587 of 2196 objects. By risk word: 34 look, 326 unknown, 148 low, 41 replaced, 38 irrelevant.

### MapObj (134)

`Game/MapObj/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| ElectricRailMoving.cpp | look | 7,244 | matches no version; much less source than machine code: `updatePointPos` |
| BrightObj.cpp | look | 5,444 | matches no version; 1 function with no body found: `checkVisible` |
| StarPiece.cpp | unknown | 15,184 | matches no version |
| NormalMapBase.cpp | unknown | 13,796 | matches no version |
| SuperSpinDriver.cpp | unknown | 12,540 | matches no version |
| Rock.cpp | unknown | 10,264 | matches no version |
| JetTurtle.cpp | unknown | 10,036 | matches no version |
| CocoNut.cpp | unknown | 10,000 | matches no version |
| GCapture.cpp | unknown | 8,976 | matches no version |
| MorphItemObjNeo.cpp | unknown | 7,808 | matches no version |
| ElectricRail.cpp | unknown | 7,728 | matches no version |
| MarioLauncher.cpp | unknown | 7,440 | matches no version; 2 functions differ between USA and KOR; 5 version switches |
| PunchingKinoko.cpp | unknown | 7,240 | matches no version |
| Sandstorm.cpp | unknown | 6,640 | matches no version |
| SpinningBox.cpp | unknown | 6,328 | matches no version |
| SpiderThread.cpp | unknown | 5,712 | matches no version |
| ItemBubble.cpp | unknown | 4,356 | matches no version |
| RailMoveObj.cpp | unknown | 4,092 | matches no version |
| AstroMapObj.cpp | unknown | 3,988 | matches no version |
| FirePressureRadiate.cpp | unknown | 3,944 | matches no version |
| MapPartsSeesaw1AxisRotator.cpp | unknown | 3,916 | matches no version |
| ChipBase.cpp | unknown | 3,640 | matches no version |
| GCaptureTarget.cpp | unknown | 3,544 | matches no version |
| SimpleBreakableObj.cpp | unknown | 3,416 | matches no version |
| StarPieceFollowGroup.cpp | unknown | 3,244 | matches no version |
| ElectricBall.cpp | unknown | 3,120 | matches no version |
| JumpStand.cpp | unknown | 3,096 | matches no version |
| AnmModelObj.cpp | unknown | 2,992 | matches no version |
| WoodBox.cpp | unknown | 2,972 | matches no version |
| LavaProminenceTriple.cpp | unknown | 2,876 | matches no version |
| SimpleMapObj.cpp | unknown | 2,744 | matches no version |
| AstroDomeOrbit.cpp | unknown | 2,724 | matches no version |
| MagicBell.cpp | unknown | 2,724 | matches no version |
| DesertLandMoveSwitch.cpp | unknown | 2,696 | matches no version |
| AstroDomeSky.cpp | unknown | 2,576 | matches no version |
| ChipGroup.cpp | unknown | 2,548 | matches no version |
| DesertMovingLand.cpp | unknown | 2,540 | matches no version |
| PhantomTorch.cpp | unknown | 2,484 | matches no version |
| DummyDisplayModel.cpp | unknown | 2,368 | matches no version |
| CoinHolder.cpp | unknown | 2,296 | matches no version |
| SpiderCoin.cpp | unknown | 2,244 | matches no version |
| SnowMan.cpp | unknown | 2,224 | matches no version |
| SandCapsulePressGround.cpp | unknown | 2,156 | matches no version |
| FlexibleSphere.cpp | unknown | 2,120 | matches no version |
| PrizeRing.cpp | unknown | 2,072 | matches no version |
| ChooChooTrain.cpp | unknown | 1,992 | matches no version |
| SwitchBox.cpp | unknown | 1,864 | matches no version |
| LavaFloater.cpp | unknown | 1,852 | matches no version |
| MercatorRailMoveParts.cpp | unknown | 1,752 | matches no version |
| ClipAreaMovable.cpp | unknown | 1,720 | matches no version |
| FountainBig.cpp | unknown | 1,716 | matches no version |
| ClipFieldFillDraw.cpp | unknown | 1,684 | matches no version |
| RockCreator.cpp | unknown | 1,656 | matches no version |
| MiniatureGalaxyHolder.cpp | unknown | 1,648 | matches no version |
| LotusLeaf.cpp | unknown | 1,560 | matches no version |
| SpinLeverSwitch.cpp | unknown | 1,468 | matches no version |
| SpinDriverCamera.cpp | unknown | 1,460 | matches no version |
| RotateMoveObj.cpp | unknown | 1,440 | matches no version |
| SubmarineVolcanoBigColumn.cpp | unknown | 1,328 | matches no version |
| PicketSwitch.cpp | unknown | 1,088 | matches no version |
| RosettaChair.cpp | unknown | 1,088 | matches no version |
| LavaHomeSeesaw.cpp | unknown | 1,080 | matches no version |
| ReverseGravityRoomPlanet.cpp | unknown | 1,020 | matches no version |
| Swinger.cpp | unknown | 1,012 | matches no version |
| MapPartsRailPosture.cpp | unknown | 1,000 | matches no version |
| MapParts.cpp | unknown | 916 | matches no version |
| MercatorRotateParts.cpp | unknown | 916 | matches no version |
| StarPieceSpot.cpp | unknown | 828 | matches no version |
| LavaBreakColumn.cpp | unknown | 820 | matches no version |
| RevolvingWay.cpp | unknown | 800 | matches no version |
| SimpleFloaterObj.cpp | unknown | 764 | matches no version |
| PeachCastleGardenPlanet.cpp | unknown | 736 | matches no version |
| SnowCapsulePlanet.cpp | unknown | 668 | matches no version |
| BenefitItemLifeUp.cpp | unknown | 660 | matches no version |
| FirePressure.cpp | unknown | 660 | matches no version |
| FloaterFloatingForce.cpp | unknown | 644 | matches no version |
| PhantomShipHandle.cpp | unknown | 604 | matches no version |
| SimpleClipPartsObj.cpp | unknown | 600 | matches no version |
| MapPartsBreaker.cpp | unknown | 596 | matches no version; 1 TODO/FIXME |
| PurpleCoinStarter.cpp | unknown | 448 | matches no version |
| SnowFloor.cpp | low | 8,832 | identical on KOR, and every USA function has the same size |
| SpiderThreadPart.cpp | low | 8,608 | identical on KOR, and every USA function has the same size; 1 TODO/FIXME |
| SnowFloorTile.cpp | low | 6,792 | identical on KOR, and every USA function has the same size |
| StarPieceDirector.cpp | low | 5,876 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |
| NoteFairy.cpp | low | 5,268 | identical on KOR, and every USA function has the same size |
| MapPartsRailMover.cpp | low | 5,084 | identical on KOR, and every USA function has the same size |
| TreasureBoxCracked.cpp | low | 4,956 | identical on KOR, and every USA function has the same size |
| RainCloud.cpp | low | 4,420 | identical on KOR, and every USA function has the same size |
| LavaProminence.cpp | low | 4,412 | identical on KOR, and every USA function has the same size; 1 TODO/FIXME |
| PressureBase.cpp | low | 4,392 | identical on KOR, and every USA function has the same size |
| MarblePlanet.cpp | low | 4,256 | identical on KOR, and every USA function has the same size |
| Shellfish.cpp | low | 4,052 | identical on KOR, and every USA function has the same size |
| BreakableCage.cpp | low | 3,904 | identical on KOR, and every USA function has the same size |
| WaterPressureBullet.cpp | low | 3,304 | identical on KOR, and every USA function has the same size |
| CrystalCageMoving.cpp | low | 2,956 | identical on KOR, and every USA function has the same size |
| GreenCaterpillarBig.cpp | low | 2,956 | identical on KOR, and every USA function has the same size |
| StarPieceMother.cpp | low | 2,644 | identical on KOR, and every USA function has the same size |
| AstroDomeCameraController.cpp | low | 2,572 | identical on KOR, and every USA function has the same size |
| HipDropTimerSwitch.cpp | low | 2,556 | identical on KOR, and every USA function has the same size |
| KeySwitch.cpp | low | 2,256 | identical on KOR, and every USA function has the same size |
| HipDropSwitch.cpp | low | 2,100 | identical on KOR, and every USA function has the same size |
| FloaterFloatingForceTypeSpring.cpp | low | 2,008 | identical on KOR, and every USA function has the same size |
| HitWallTimerSwitch.cpp | low | 1,984 | identical on KOR, and every USA function has the same size |
| MapPartsSeesaw2AxisRotator.cpp | low | 1,960 | identical on KOR, and every USA function has the same size |
| BigBubbleGenerator.cpp | low | 1,928 | identical on KOR, and every USA function has the same size |
| GCaptureRibbon.cpp | low | 1,916 | identical on KOR, and every USA function has the same size |
| Fountain.cpp | low | 1,832 | identical on KOR, and every USA function has the same size |
| ShockWaveGenerator.cpp | low | 1,824 | identical on KOR; 2 functions differ on USA, the .cpp has 3 version switches; also JPN |
| PhantomShipBoxFloater.cpp | low | 1,740 | identical on KOR, and every USA function has the same size |
| HipDropMoveObj.cpp | low | 1,736 | identical on KOR, and every USA function has the same size |
| HipDropRock.cpp | low | 1,712 | identical on KOR, and every USA function has the same size |
| BigBubbleHolder.cpp | low | 1,708 | identical on KOR, and every USA function has the same size |
| PTimerSwitch.cpp | low | 1,660 | identical on KOR, and every USA function has the same size |
| SpiderThreadMainPoint.cpp | low | 1,640 | identical on KOR, and every USA function has the same size |
| Banekiti.cpp | low | 1,612 | identical on KOR, and every USA function has the same size |
| MapObjActorInitInfo.cpp | low | 1,548 | identical on KOR, and every USA function has the same size |
| LavaStrangeRock.cpp | low | 1,520 | identical on KOR, and every USA function has the same size |
| BigBubbleMoveLimitter.cpp | low | 1,496 | identical on KOR, and every USA function has the same size |
| SpiderThreadPoint.cpp | low | 1,496 | identical on KOR, and every USA function has the same size |
| SpaceShipStep.cpp | low | 1,492 | identical on KOR, and every USA function has the same size |
| BigBubbleDrawer.cpp | low | 1,464 | identical on KOR, and every USA function has the same size |
| ClipAreaDropLaser.cpp | low | 1,288 | identical on KOR, and every USA function has the same size |
| TreasureSpot.cpp | low | 1,148 | identical on KOR, and every USA function has the same size |
| LavaGalaxyParts.cpp | low | 1,092 | identical on KOR, and every USA function has the same size; 2 TODO/FIXME |
| TimerMoveWall.cpp | low | 1,056 | identical on KOR, and every USA function has the same size |
| LavaHomeVolcanoFlow.cpp | low | 1,000 | identical on KOR, and every USA function has the same size |
| LavaJamboSunPlanet.cpp | low | 988 | identical on KOR, and every USA function has the same size |
| HatchWaterPlanet.cpp | low | 936 | identical on KOR, and every USA function has the same size |
| AirBubbleGenerator.cpp | low | 908 | identical on KOR, and every USA function has the same size |
| BattleShipElevator.cpp | low | 804 | identical on KOR, and every USA function has the same size |
| SandCapsuleInsidePlanet.cpp | low | 672 | identical on KOR, and every USA function has the same size |
| TransparentWall.cpp | low | 624 | identical on KOR, and every USA function has the same size |
| WaterPressure.cpp | low | 608 | identical on KOR, and every USA function has the same size |
| AirBubbleHolder.cpp | low | 572 | identical on KOR, and every USA function has the same size |

### Player (67)

`Game/Player/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| MarioActor.cpp | look | 27,488 | matches no version; 5 TODO/FIXME; links a decomp.me scratch |
| MarioActorTakeMsg.cpp | look | 4,536 | matches no version; 1 TODO/FIXME |
| MarioSwim.cpp | unknown | 34,892 | matches no version |
| Mario.cpp | unknown | 23,320 | matches no version |
| MarioDamage.cpp | unknown | 12,756 | matches no version |
| MarioActorSpecialDraw.cpp | unknown | 12,340 | matches no version |
| MarioAnimator.cpp | unknown | 11,928 | matches no version |
| MarioMove.cpp | unknown | 10,792 | matches no version |
| MarioEffect.cpp | unknown | 10,672 | matches no version |
| MarioAccess.cpp | unknown | 9,584 | matches no version |
| MarioActorDraw.cpp | unknown | 9,400 | matches no version |
| MarioWall.cpp | unknown | 9,328 | matches no version |
| MarioHang.cpp | unknown | 9,300 | matches no version |
| MarioWalk.cpp | unknown | 8,860 | matches no version |
| GhostPlayer.cpp | unknown | 8,612 | matches no version |
| J3DModelX.cpp | unknown | 7,420 | matches no version |
| MarioActorParts.cpp | unknown | 6,292 | matches no version |
| MarioActorShadow.cpp | unknown | 6,144 | matches no version |
| MarioActorDefensiveMsg.cpp | unknown | 6,072 | matches no version |
| MarioWarp.cpp | unknown | 5,520 | matches no version; 1 version switch |
| MarioSlip.cpp | unknown | 5,280 | matches no version |
| MarioActorGravity.cpp | unknown | 4,680 | matches no version |
| MarioModule.cpp | unknown | 4,576 | matches no version |
| MarioActorSensor.cpp | unknown | 4,312 | matches no version; 2 version switches |
| MarioSearchLight.cpp | unknown | 3,780 | matches no version |
| MarioRecovery.cpp | unknown | 3,776 | matches no version |
| MarioRabbit.cpp | unknown | 3,748 | matches no version |
| MarioSpecial.cpp | unknown | 3,712 | matches no version |
| MarioTask.cpp | unknown | 3,500 | matches no version |
| MarioMove2D.cpp | unknown | 3,228 | matches no version |
| MarioSkate.cpp | unknown | 3,184 | matches no version |
| MarioFlip.cpp | unknown | 3,056 | matches no version; 1 TODO/FIXME |
| MarioWait.cpp | unknown | 2,960 | matches no version |
| MarioSlider.cpp | unknown | 2,916 | matches no version |
| MarioBee.cpp | unknown | 2,736 | matches no version |
| MarioActorPunch.cpp | unknown | 2,656 | matches no version; 1 TODO/FIXME |
| MarioActorMorph.cpp | unknown | 2,600 | matches no version |
| MarioSideStep.cpp | unknown | 2,428 | matches no version |
| MarioStick.cpp | unknown | 2,140 | matches no version |
| MarioSlope.cpp | unknown | 2,060 | matches no version |
| MarioActorGameOver.cpp | unknown | 2,040 | matches no version |
| MarioAnimationEfx.cpp | unknown | 2,000 | matches no version |
| MarioStep.cpp | unknown | 1,944 | matches no version; 1 function differs between USA and KOR; 1 version switch |
| MarioBlown.cpp | unknown | 1,920 | matches no version |
| MarioActorHand.cpp | unknown | 1,916 | matches no version |
| MarioFaint.cpp | unknown | 1,736 | matches no version |
| MarioDamageFreeze.cpp | unknown | 1,660 | matches no version |
| MarioFrontStep.cpp | unknown | 1,508 | matches no version |
| MarioSpin.cpp | unknown | 1,412 | matches no version |
| MarioBump.cpp | unknown | 1,408 | matches no version |
| MarioFpView.cpp | unknown | 1,392 | matches no version |
| MarioFlow.cpp | unknown | 1,348 | matches no version |
| MarioDamageParalyze.cpp | unknown | 1,244 | matches no version |
| MarioState.cpp | unknown | 1,172 | matches no version |
| MarioSukekiyo.cpp | unknown | 1,036 | matches no version |
| PlayerEventRaceDown.cpp | unknown | 988 | matches no version |
| MarioMagic.cpp | unknown | 936 | matches no version |
| MarioTalk.cpp | unknown | 832 | matches no version |
| PlayerEventGhostRaceDown.cpp | unknown | 780 | matches no version |
| PlayerEventDown.cpp | unknown | 756 | matches no version |
| PlayerEventFireDown.cpp | unknown | 752 | matches no version |
| MarioClimb.cpp | unknown | 700 | matches no version |
| MarioNullBck.cpp | unknown | 680 | matches no version |
| PlayerEventAbyss.cpp | unknown | 660 | matches no version |
| MarioActorOffensiveMsg.cpp | low | 6,808 | identical on KOR, and every USA function has the same size |
| MarioActorBlackHole.cpp | low | 1,336 | identical on KOR, and every USA function has the same size |
| GhostPacket.cpp | low | 356 | identical on KOR, and every USA function has the same size |

### Screen (45)

`Game/Screen/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| PowerStarList.cpp | look | 8,316 | identical on KOR; 3 functions differ on USA, the .cpp has 3 version switches; also JPN; 5 functions with no body found: `drawForMessageBoardCapture`, `exeCaptureStart` |
| THPSimplePlayerWrapper.cpp | look | 6,864 | matches no version; 8 functions differ between USA and KOR; 34 functions with no body found: `dvdCallBackFunc`, `quit`; 2 TODO/FIXME; 12 version switches |
| MiiSelect.cpp | look | 5,480 | matches no version; much less source than machine code: `collectValidMiiIndex` |
| CustomTagProcessor.cpp | unknown | 16,768 | matches no version; 9 functions differ between USA and KOR; 15 version switches |
| LayoutManager.cpp | unknown | 8,336 | matches no version |
| MoviePlayingSequence.cpp | unknown | 3,720 | matches no version |
| StarPointerDirector.cpp | unknown | 3,472 | matches no version; 4 functions differ between USA and KOR; 1 version switch |
| WaterCameraFilter.cpp | unknown | 2,980 | matches no version |
| StarPointerBlur.cpp | unknown | 2,468 | matches no version |
| ImageEffectDirector.cpp | unknown | 2,456 | matches no version |
| GalaxyInfoLayoutSetter.cpp | unknown | 2,388 | matches no version |
| GalaxyMapDomeIcon.cpp | unknown | 2,280 | matches no version |
| GalaxyNamePlateDrawer.cpp | unknown | 2,208 | matches no version |
| FileSelectNumber.cpp | unknown | 2,020 | matches no version |
| WipeFade.cpp | unknown | 1,144 | matches no version |
| SceneWipeHolder.cpp | unknown | 1,136 | matches no version |
| GalaxyMap.cpp | low | 10,000 | identical on KOR; 8 functions differ on USA, the .cpp has 8 version switches; also JPN |
| StarPointerLayout.cpp | low | 9,680 | identical on KOR; 3 functions differ on USA, the .cpp has 7 version switches; also JPN; 1 TODO/FIXME |
| ScenarioSelectLayout.cpp | low | 8,672 | identical on KOR; 2 functions differ on USA, the .cpp has 2 version switches; also JPN |
| GalaxyMapController.cpp | low | 7,484 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |
| StaffRoll.cpp | low | 7,304 | identical on KOR; 3 functions differ on USA, the .cpp has 4 version switches; also JPN |
| MeterLayout.cpp | low | 4,560 | identical on KOR, and every USA function has the same size; links a decomp.me scratch |
| StarPieceCounter.cpp | low | 2,976 | identical on KOR, and every USA function has the same size |
| ImageEffectLocalUtil.cpp | low | 2,952 | identical on KOR, and every USA function has the same size |
| SuddenDeathMeter.cpp | low | 2,868 | identical on KOR, and every USA function has the same size |
| TitleSequenceProduct.cpp | low | 2,476 | identical on KOR, and every USA function has the same size; also JPN; 1 TODO/FIXME |
| StarPointerTarget.cpp | low | 2,432 | identical on KOR, and every USA function has the same size |
| ScreenBlurEffect.cpp | low | 1,992 | identical on KOR, and every USA function has the same size |
| GalaxyNamePlate.cpp | low | 1,784 | identical on KOR, and every USA function has the same size; also JPN |
| CometRetryButton.cpp | low | 1,676 | identical on KOR, and every USA function has the same size; 1 TODO/FIXME |
| StarPointerController.cpp | low | 1,552 | identical on KOR; 3 functions differ on USA, the .cpp has 3 version switches; also JPN; 1 TODO/FIXME |
| FullnessMeter.cpp | low | 1,424 | identical on KOR, and every USA function has the same size |
| PlayerLeft.cpp | low | 1,420 | identical on KOR, and every USA function has the same size |
| SubMeterLayout.cpp | low | 1,352 | identical on KOR, and every USA function has the same size |
| GalaxyMapGalaxyDetail.cpp | low | 1,344 | identical on KOR, and every USA function has the same size |
| LayoutActor.cpp | low | 1,296 | identical on KOR, and every USA function has the same size |
| PlayerMissLeft.cpp | low | 1,216 | identical on KOR, and every USA function has the same size |
| LayoutCoreUtil.cpp | low | 1,208 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch |
| HeatHazeEffect.cpp | low | 1,168 | identical on KOR, and every USA function has the same size |
| StarCounter.cpp | low | 1,156 | identical on KOR, and every USA function has the same size |
| PurpleCoinCounter.cpp | low | 1,104 | identical on KOR, and every USA function has the same size |
| ProloguePictureBook.cpp | low | 1,080 | identical on KOR, and every USA function has the same size |
| CenterScreenBlur.cpp | low | 928 | identical on KOR, and every USA function has the same size |
| CountUpPaneRumbler.cpp | low | 380 | identical on KOR, and every USA function has the same size |
| IsbnManager.cpp | low | 0 | no address range on the USA disc, so it may not be linked there; identical on KOR |

### NPC (38)

`Game/NPC/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| PenguinRacer.cpp | look | 5,912 | matches no version; 1 TODO/FIXME |
| PenguinSkater.cpp | look | 5,440 | matches no version; 1 TODO/FIXME |
| MiiFacePartsHolder.cpp | look | 3,436 | matches no version; 9 functions with no body found: `reinitCharModel`, `isInitEnd` |
| KinopioAstro.cpp | look | 2,976 | matches no version; 2 functions differ between USA and KOR; 1 function with no body found: `sendLetter`; 3 version switches |
| TicoFat.cpp | unknown | 11,064 | matches no version |
| Syati.cpp | unknown | 9,424 | matches no version |
| NPCActor.cpp | unknown | 7,384 | matches no version |
| TalkDirector.cpp | unknown | 6,364 | matches no version |
| Rabbit.cpp | unknown | 6,208 | matches no version |
| CareTaker.cpp | unknown | 5,864 | matches no version |
| Tico.cpp | unknown | 5,480 | matches no version |
| TrickRabbitSnow.cpp | unknown | 4,904 | matches no version; 1 function differs between USA and KOR; 1 version switch |
| StrayTico.cpp | unknown | 4,512 | matches no version |
| TrickRabbitSnowCollect.cpp | unknown | 4,036 | matches no version |
| TalkMessageCtrl.cpp | unknown | 3,928 | matches no version; 2 functions differ between USA and KOR; 2 version switches |
| TicoComet.cpp | unknown | 3,892 | matches no version |
| PenguinCoach.cpp | unknown | 3,880 | matches no version |
| RosettaDemoAstroDome.cpp | unknown | 3,608 | matches no version; 1 TODO/FIXME |
| Penguin.cpp | unknown | 3,568 | matches no version |
| Rosetta.cpp | unknown | 3,204 | matches no version |
| TalkState.cpp | unknown | 3,196 | matches no version; 1 TODO/FIXME |
| RosettaDemoHeavensDoor.cpp | unknown | 3,032 | matches no version |
| HoneyBee.cpp | unknown | 2,688 | matches no version |
| ButlerMap.cpp | unknown | 2,508 | matches no version |
| TicoShop.cpp | unknown | 1,792 | matches no version |
| TicoDemoGetPower.cpp | unknown | 996 | matches no version |
| RosettaDemoEpilogue.cpp | unknown | 636 | matches no version |
| ButlerStateStarPieceReaction.cpp | unknown | 460 | matches no version |
| LuigiNPC.cpp | low | 4,664 | identical on KOR, and every USA function has the same size |
| RunawayTico.cpp | low | 3,784 | identical on KOR, and every USA function has the same size |
| TeresaRacer.cpp | low | 3,704 | identical on KOR, and every USA function has the same size |
| TicoRail.cpp | low | 3,692 | identical on KOR, and every USA function has the same size |
| PenguinStudent.cpp | low | 2,416 | identical on KOR, and every USA function has the same size |
| PenguinRacerLeader.cpp | low | 2,020 | identical on KOR, and every USA function has the same size |
| TalkTextFormer.cpp | low | 1,508 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |
| RosettaReading.cpp | low | 1,392 | identical on KOR, and every USA function has the same size |
| TicoDomeLecture.cpp | low | 1,192 | identical on KOR, and every USA function has the same size |
| SignBoard.cpp | low | 656 | identical on KOR, and every USA function has the same size |

### Boss (35)

`Game/Boss/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| TripodBoss.cpp | look | 12,932 | matches no version; 1 TODO/FIXME |
| SkeletalFishGuard.cpp | look | 9,392 | matches no version; 2 TODO/FIXME |
| TombSpiderFunction.cpp | look | 4,696 | matches no version; 1 TODO/FIXME |
| OtaKing.cpp | unknown | 14,708 | matches no version |
| SkeletalFishBoss.cpp | unknown | 14,032 | matches no version; 1 function differs between USA and KOR; 2 version switches |
| Dodoryu.cpp | unknown | 12,032 | matches no version |
| DodoryuStateLv2.cpp | unknown | 11,564 | matches no version |
| BossBegoman.cpp | unknown | 11,184 | matches no version |
| TripodBossLeg.cpp | unknown | 9,132 | matches no version |
| DinoPackun.cpp | unknown | 7,280 | matches no version |
| DodoryuStateLv1.cpp | unknown | 5,156 | matches no version |
| BossStinkBug.cpp | unknown | 5,028 | matches no version |
| DinoPackunBattleVs2Lv1.cpp | unknown | 4,624 | matches no version |
| SkeletalFishBaby.cpp | unknown | 4,092 | matches no version |
| KoopaFunction.cpp | unknown | 3,988 | matches no version; 1 TODO/FIXME |
| BossKameck.cpp | unknown | 3,892 | matches no version |
| TombSpiderActionBase.cpp | unknown | 3,544 | matches no version |
| Polta.cpp | unknown | 3,488 | matches no version |
| TripodBossKillerGenerater.cpp | unknown | 3,460 | matches no version |
| TombSpiderDemo.cpp | unknown | 3,048 | matches no version |
| TripodBossGuardWall.cpp | unknown | 2,520 | matches no version |
| TombSpiderSensorCtrl.cpp | unknown | 2,176 | matches no version |
| TripodBossCore.cpp | unknown | 2,088 | matches no version |
| TripodBossMovableArea.cpp | unknown | 1,996 | matches no version |
| DinoPackunFire.cpp | unknown | 1,704 | matches no version |
| DinoPackunBattleEggVs2.cpp | unknown | 1,568 | matches no version |
| DinoPackunBattleEgg.cpp | unknown | 1,564 | matches no version |
| TombSpiderAcid.cpp | unknown | 1,400 | matches no version |
| DinoPackunTailPart.cpp | unknown | 1,244 | matches no version |
| TripodBossRotateParts.cpp | unknown | 720 | matches no version |
| BossKameckBattleDemo.cpp | low | 4,268 | identical on KOR, and every USA function has the same size |
| KoopaBattleStairsVs1.cpp | low | 3,280 | identical on KOR, and every USA function has the same size; 1 TODO/FIXME |
| KoopaStateAttackHipDrop.cpp | low | 2,848 | identical on KOR, and every USA function has the same size |
| TripodBossBreakMovement.cpp | low | 1,496 | identical on KOR, and every USA function has the same size |
| KoopaBattleStairsVs3.cpp | low | 1,196 | identical on KOR, and every USA function has the same size |

### Map (30)

`Game/Map/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| FileSelector.cpp | look | 17,176 | matches no version; 3 functions differ between USA and KOR; 2 functions with no body found: `isUserFileMiiIdValid`, `getUserFileMiiIndex`; 3 version switches |
| RaceManager.cpp | look | 8,764 | matches no version; 1 TODO/FIXME |
| WaterPlant.cpp | look | 4,804 | matches no version; 1 TODO/FIXME |
| OceanSphere.cpp | unknown | 12,476 | matches no version |
| WaterRoad.cpp | unknown | 11,644 | matches no version; links a decomp.me scratch |
| KCollision.cpp | unknown | 11,120 | matches no version |
| OceanRingDrawer.cpp | unknown | 7,756 | matches no version |
| Flag.cpp | unknown | 6,708 | matches no version |
| OceanRing.cpp | unknown | 6,540 | matches no version |
| BezierRail.cpp | unknown | 4,496 | matches no version |
| PlanetMapCreator.cpp | unknown | 3,776 | matches no version; 1 TODO/FIXME |
| WhirlPoolAccelerator.cpp | unknown | 3,708 | matches no version |
| LightFunction.cpp | unknown | 3,464 | matches no version |
| ScenarioSelectStar.cpp | unknown | 3,092 | matches no version; 1 TODO/FIXME |
| OceanRingPipeOutside.cpp | unknown | 2,736 | matches no version |
| CollisionCode.cpp | unknown | 2,720 | matches no version |
| OceanRingPipeInside.cpp | unknown | 2,488 | matches no version |
| PlanetMap.cpp | unknown | 2,440 | matches no version |
| OceanRingPipe.cpp | unknown | 2,372 | matches no version; 1 TODO/FIXME |
| RaceRail.cpp | unknown | 1,884 | matches no version; 1 TODO/FIXME |
| LightPointCtrl.cpp | unknown | 1,440 | matches no version |
| SleepControllerHolder.cpp | unknown | 1,368 | matches no version |
| RailPart.cpp | unknown | 900 | matches no version |
| FileSelectSky.cpp | unknown | 820 | matches no version |
| LightDataHolder.cpp | unknown | 360 | matches no version |
| SphereSelectorHandle.cpp | low | 4,580 | identical on KOR, and every USA function has the same size |
| KoopaBattleMapStair.cpp | low | 2,852 | identical on KOR, and every USA function has the same size |
| Halo.cpp | low | 2,188 | identical on KOR, and every USA function has the same size |
| HitInfo.cpp | low | 1,772 | identical on KOR, and every USA function has the same size |
| CollisionDirector.cpp | low | 436 | identical on KOR, and every USA function has the same size |

### System (26)

`Game/System/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| Overwrite.cpp | look | 11,996 | matches no version; 2 TODO/FIXME |
| GameDataFunction.cpp | look | 5,104 | matches no version; 1 function differs between USA and KOR; 1 TODO/FIXME; 2 version switches |
| GameSequenceFunction.cpp | look | 3,044 | identical on KOR, and every USA function has the same size; 1 function with no body found: `getNWC24Messenger`; much less source than machine code: `requestPrepareResetNWC24`, `resetNWC24` |
| HomeButtonMenuWrapper.cpp | look | 396 | matches no version; 8 functions with no body found: `setupRsoHomeButtonMenu`, `HBMCreate` |
| StorySequenceExecutor.cpp | unknown | 6,832 | matches no version |
| GameSystemSceneController.cpp | unknown | 5,372 | matches no version; 1 function differs between USA and KOR; 2 version switches |
| MainLoopFramework.cpp | unknown | 5,124 | matches no version |
| ScenarioDataParser.cpp | unknown | 4,624 | matches no version |
| SpinDriverPathStorage.cpp | unknown | 3,696 | matches no version |
| GameSystem.cpp | unknown | 2,840 | matches no version |
| GameDataGalaxyStorage.cpp | unknown | 2,624 | matches no version; links a decomp.me scratch |
| ResourceHolderManager.cpp | unknown | 2,252 | matches no version |
| DrawBufferGroup.cpp | unknown | 1,952 | matches no version |
| WPadAcceleration.cpp | unknown | 1,916 | matches no version |
| GameSystemObjHolder.cpp | unknown | 1,804 | matches no version |
| FindingLuigiEventScheduler.cpp | unknown | 1,792 | matches no version |
| LayoutHolder.cpp | unknown | 1,728 | identical on JPN; 2 version switches |
| DrawBufferHolder.cpp | unknown | 1,384 | matches no version; 1 TODO/FIXME |
| GameSequenceDirector.cpp | unknown | 784 | matches no version |
| StarPointerOnOffController.cpp | low | 4,516 | identical on KOR, and every USA function has the same size; also JPN |
| GameSystemResetAndPowerProcess.cpp | low | 2,380 | identical on KOR, and every USA function has the same size |
| DrawSyncManager.cpp | low | 1,780 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |
| AudSystemWrapper.cpp | low | 1,364 | identical on KOR, and every USA function has the same size |
| GameSystemFontHolder.cpp | low | 932 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |
| RenderMode.cpp | low | 468 | identical on KOR, and every USA function has the same size |
| StationedFileInfo.cpp | low | 12 | identical on KOR, and every USA function has the same size |

### Util (24)

`Game/Util/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| LiveActorUtil.cpp | look | 27,948 | matches no version; 1 function differs between USA and KOR, **no version switch in the .cpp** |
| LayoutUtil.cpp | look | 12,832 | matches no version; 1 function differs between USA and KOR, **no version switch in the .cpp** |
| StarPointerUtil.cpp | look | 11,064 | identical on KOR; 8 functions differ on USA, **but the .cpp has no version switch** (a header may); also JPN |
| CameraUtil.cpp | look | 8,608 | matches no version; 2 TODO/FIXME |
| EventUtil.cpp | look | 6,204 | identical on KOR; 3 functions differ on USA, **but the .cpp has no version switch** (a header may) |
| JMapUtil.cpp | look | 4,816 | matches no version; 1 TODO/FIXME |
| MtxUtil.cpp | unknown | 9,528 | matches no version |
| ModelUtil.cpp | unknown | 7,364 | matches no version |
| PlayerUtil.cpp | unknown | 5,872 | matches no version |
| DrawUtil.cpp | unknown | 5,748 | matches no version |
| DemoUtil.cpp | unknown | 5,460 | matches no version |
| ActorShadowLocalUtil.cpp | unknown | 4,452 | matches no version |
| FurDrawer.cpp | unknown | 3,540 | matches no version |
| FootPrint.cpp | unknown | 1,940 | matches no version |
| SystemUtil.cpp | unknown | 1,148 | matches no version |
| LingcodPatch.c | unknown | 0 | no address range on the USA disc, so it may not be linked there; identical on SHIELD |
| OctahedronBezierSurface.cpp | low | 4,380 | identical on KOR, and every USA function has the same size |
| FurShader.cpp | low | 3,036 | identical on KOR, and every USA function has the same size |
| FileUtil.cpp | low | 2,796 | identical on KOR; 3 functions differ on USA, the .cpp has 1 version switch; also JPN |
| FurMulti.cpp | low | 2,244 | identical on KOR, and every USA function has the same size |
| MessageUtil.cpp | low | 1,852 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |
| FixedPosition.cpp | low | 1,148 | identical on KOR, and every USA function has the same size |
| ValueControl.cpp | low | 500 | identical on KOR, and every USA function has the same size |
| TriangleFilter.cpp | low | 244 | identical on KOR, and every USA function has the same size |

### Enemy (19)

`Game/Enemy/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| IceMerameraKing.cpp | look | 11,920 | matches no version; 1 TODO/FIXME |
| BegomanBase.cpp | unknown | 13,048 | matches no version |
| DharmaSambo.cpp | unknown | 11,252 | matches no version |
| Unizo.cpp | unknown | 10,016 | matches no version |
| Petari.cpp | unknown | 9,652 | matches no version |
| KoopaJrShip.cpp | unknown | 9,184 | matches no version |
| BasaBasa.cpp | unknown | 9,156 | matches no version |
| BegomanSpring.cpp | unknown | 8,872 | matches no version |
| JumpGuarder.cpp | unknown | 6,968 | matches no version |
| Mogucchi.cpp | unknown | 5,788 | matches no version |
| EyeBeamer.cpp | unknown | 4,872 | matches no version |
| RingBeam.cpp | unknown | 4,872 | matches no version |
| FireBubble.cpp | unknown | 4,504 | matches no version |
| KameckBeam.cpp | unknown | 4,384 | matches no version |
| KirairaChain.cpp | unknown | 3,916 | matches no version |
| KoopaJrShipCannonShell.cpp | unknown | 3,540 | matches no version |
| MoguStone.cpp | unknown | 3,504 | matches no version |
| StinkBugBase.cpp | unknown | 1,596 | matches no version |
| BegomanSpike.cpp | low | 7,420 | identical on KOR, and every USA function has the same size; also JPN |

### JAudio2 (12)

`JSystem/JAudio2/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| JASAramStream.cpp | look | 5,516 | matches no version; 11 functions with no body found: `initSystem`, `getBlockSamples` |
| JASTrack.cpp | unknown | 10,128 | matches no version |
| JAUSectionHeap.cpp | unknown | 7,716 | matches no version |
| JASChannel.cpp | unknown | 5,020 | matches no version |
| JAISeMgr.cpp | unknown | 4,156 | matches no version |
| JAUSoundAnimator.cpp | unknown | 1,812 | matches no version |
| JASDSPInterface.cpp | unknown | 1,600 | matches no version |
| JAUSoundTable.cpp | unknown | 1,288 | matches no version |
| JASBasicInst.cpp | unknown | 1,116 | matches no version |
| JAISeq.cpp | low | 3,044 | identical on KOR, and every USA function has the same size; 1 TODO/FIXME |
| JAIStream.cpp | low | 2,404 | identical on KOR, and every USA function has the same size |
| JASBasicWaveBank.cpp | low | 1,904 | identical on KOR, and every USA function has the same size |

### Camera (11)

`Game/Camera/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| CameraInwardSphere.cpp | look | 2,328 | identical on KOR; 1 function differs on USA, **but the .cpp has no version switch** (a header may) |
| CameraDirector.cpp | unknown | 9,156 | matches no version |
| CameraHeightArrange.cpp | unknown | 4,828 | matches no version |
| CameraParamChunk.cpp | unknown | 3,492 | matches no version |
| CameraDPD.cpp | unknown | 2,912 | matches no version |
| CameraContext.cpp | unknown | 1,812 | matches no version |
| CameraCalc.cpp | unknown | 1,704 | matches no version |
| CamKarikariEffector.cpp | unknown | 1,188 | matches no version |
| CameraRotChecker.cpp | unknown | 516 | matches no version |
| CameraFollow.cpp | low | 5,080 | identical on KOR; 3 functions differ on USA, the .cpp has 1 version switch; also JPN; 1 TODO/FIXME |
| CameraFixedPoint.cpp | low | 1,184 | identical on KOR, and every USA function has the same size |

### JKernel (10)

`JSystem/JKernel/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| JKRDvdRipper.cpp | unknown | 3,112 | matches no version |
| JKRDvdArchive.cpp | unknown | 2,884 | matches no version |
| JKRHeap.cpp | unknown | 2,460 | matches no version |
| JKRThread.cpp | unknown | 1,564 | matches no version |
| JKRDvdFile.cpp | unknown | 1,460 | matches no version |
| JKRDvdAramRipper.cpp | low | 3,428 | identical on KOR, and every USA function has the same size |
| JKRCompArchive.cpp | low | 3,264 | identical on KOR, and every USA function has the same size |
| JKRUnitHeap.cpp | low | 3,012 | identical on KOR, and every USA function has the same size |
| JKRSolidHeap.cpp | low | 1,904 | identical on KOR, and every USA function has the same size |
| JKRDecomp.cpp | low | 1,764 | identical on KOR, and every USA function has the same size |

### LiveActor (7)

`Game/LiveActor/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| ModelManager.cpp | unknown | 3,356 | matches no version |
| ShadowSurfaceBox.cpp | unknown | 1,360 | matches no version |
| ShadowVolumeCylinder.cpp | unknown | 532 | matches no version |
| LodCtrl.cpp | low | 3,064 | identical on KOR, and every USA function has the same size |
| ShadowSurfaceOval.cpp | low | 804 | identical on KOR, and every USA function has the same size |
| ShadowSurfaceDrawer.cpp | low | 488 | identical on KOR, and every USA function has the same size |
| ShadowSurfaceCircle.cpp | low | 484 | identical on KOR, and every USA function has the same size |

### JParticle (6)

`JSystem/JParticle/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| JPABaseShape.cpp | unknown | 8,132 | matches no version |
| JPAParticle.cpp | unknown | 4,152 | matches no version |
| JPAFieldBlock.cpp | unknown | 2,988 | matches no version; links a decomp.me scratch |
| JPAMath.cpp | unknown | 1,228 | matches no version |
| JPAResource.cpp | low | 10,584 | identical on KOR, and every USA function has the same size |
| JPADynamicsBlock.cpp | low | 3,060 | identical on KOR, and every USA function has the same size |

### Animation (5)

`Game/Animation/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| XanimeCore.cpp | unknown | 9,040 | matches no version |
| AnmPlayer.cpp | unknown | 5,880 | matches no version |
| XanimePlayer.cpp | unknown | 5,004 | matches no version |
| XanimeResource.cpp | unknown | 3,540 | matches no version |
| BckCtrl.cpp | unknown | 1,924 | matches no version |

### AreaObj (4)

`Game/AreaObj/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| CollisionArea.cpp | unknown | 5,636 | matches no version |
| MercatorTransformCube.cpp | unknown | 4,636 | matches no version |
| AreaForm.cpp | unknown | 3,764 | matches no version |
| AreaObj.cpp | unknown | 1,984 | matches no version |

### J3DGraphBase (4)

`JSystem/J3DGraphBase/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| J3DMatBlock.cpp | unknown | 28,680 | matches no version |
| J3DMaterial.cpp | unknown | 7,080 | matches no version |
| J3DPacket.cpp | unknown | 2,788 | matches no version |
| J3DTevs.cpp | low | 3,856 | identical on KOR, and every USA function has the same size |

### libnw4r_lyt (4)

`nw4r/lyt/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| lyt_animation.cpp | look | 3,620 | identical on KOR; 1 function differs on USA, **but the .cpp has no version switch** (a header may); also JPN |
| lyt_layout.cpp | look | 3,232 | identical on KOR; 1 function differs on USA, **but the .cpp has no version switch** (a header may); also JPN |
| lyt_textBox.cpp | low | 3,588 | identical on KOR; 3 functions differ on USA, the .cpp has 2 version switches; also JPN |
| lyt_init.cpp | low | 84 | identical on KOR, and every USA function has the same size; also JPN |

### AudioLib (3)

`Game/AudioLib/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| AudSystem.cpp | look | 16,236 | matches no version; 2 TODO/FIXME |
| OverwriteJAudio.cpp | low | 1,864 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |
| AudParams.cpp | low | 0 | no address range on the USA disc, so it may not be linked there; identical on KOR; also JPN |

### Effect (3)

`Game/Effect/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| MultiEmitter.cpp | unknown | 4,536 | matches no version |
| MultiEmitterCallBack.cpp | unknown | 3,676 | matches no version |
| AutoEffectInfo.cpp | unknown | 1,532 | matches no version |

### J2DGraph (3)

`JSystem/J2DGraph/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| J2DPicture.cpp | unknown | 10,804 | matches no version |
| J2DPane.cpp | unknown | 4,932 | matches no version |
| J2DGrafContext.cpp | unknown | 2,336 | matches no version |

### J3DGraphAnimator (3)

`JSystem/J3DGraphAnimator/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| J3DAnimation.cpp | look | 15,432 | matches no version; 1 function with no body found: `OSf32tos16`; 1 inline assembly |
| J3DCluster.cpp | unknown | 2,524 | matches no version |
| J3DMtxBuffer.cpp | low | 3,384 | identical on KOR, and every USA function has the same size; 4 inline assembly |

### Scene (3)

`Game/Scene/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| PlacementInfoOrdered.cpp | unknown | 2,152 | matches no version |
| IntermissionScene.cpp | unknown | 740 | matches no version |
| LogoScene.cpp | low | 1,844 | identical on KOR; 19 functions differ on USA, the .cpp has 14 version switches; also JPN |

### Demo (2)

`Game/Demo/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| GrandStarReturnDemoStarter.cpp | unknown | 3,424 | matches no version |
| DemoCastGroup.cpp | unknown | 616 | matches no version |

### RhythmLib (2)

`Game/RhythmLib/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| AudRhythmSeqParser.cpp | unknown | 3,800 | matches no version; 3 TODO/FIXME |
| AudMeSeqReader.cpp | unknown | 356 | matches no version |

### Gravity (1)

`Game/Gravity/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| CubeGravity.cpp | unknown | 3,236 | matches no version |

### J3DGraphLoader (1)

`JSystem/J3DGraphLoader/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| J3DAnmLoader.cpp | low | 6,252 | identical on KOR, and every USA function has the same size |

### JMath (1)

`JSystem/JMath/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| JMATrigonometric.cpp | unknown | 1,036 | matches no version |

### JSupport (1)

`JSystem/JSupport/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| JSUInputStream.cpp | unknown | 424 | matches no version |

### NameObj (1)

`Game/NameObj/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| NameObjFactory.cpp | unknown | 36,248 | matches no version; 1 version switch |

### Ride (1)

`Game/Ride/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| Plant.cpp | unknown | 8,468 | matches no version |

### libnw4r_db (1)

`nw4r/db/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| db_assert.cpp | low | 732 | identical on KOR, and every USA function has the same size; also JPN; 1 inline assembly |

### libnw4r_math (1)

`nw4r/math/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| math_triangular.cpp | low | 200 | identical on KOR, and every USA function has the same size; also JPN |

### bte (16), dropped from the build

`RVL_SDK/bte/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| btm_sec.c | irrelevant | 12,228 | identical on KOR, and every USA function has the same size |
| l2c_utils.c | irrelevant | 7,876 | identical on KOR, and every USA function has the same size |
| bta_hh_act.c | irrelevant | 5,960 | identical on KOR, and every USA function has the same size |
| rfc_ts_frames.c | irrelevant | 5,704 | identical on KOR, and every USA function has the same size |
| l2c_csm.c | irrelevant | 5,340 | identical on KOR, and every USA function has the same size |
| port_rfc.c | irrelevant | 5,116 | identical on KOR, and every USA function has the same size |
| rfc_port_fsm.c | irrelevant | 4,512 | identical on KOR, and every USA function has the same size |
| l2c_link.c | irrelevant | 4,492 | identical on KOR, and every USA function has the same size; 2 TODO/FIXME |
| l2c_main.c | irrelevant | 4,144 | identical on KOR, and every USA function has the same size; 1 TODO/FIXME |
| rfc_mx_fsm.c | irrelevant | 3,140 | identical on KOR, and every USA function has the same size |
| l2c_api.c | irrelevant | 3,020 | identical on KOR, and every USA function has the same size |
| rfc_l2cap_if.c | irrelevant | 2,356 | identical on KOR, and every USA function has the same size |
| rfc_utils.c | irrelevant | 2,016 | identical on KOR, and every USA function has the same size |
| port_utils.c | irrelevant | 1,496 | identical on KOR, and every USA function has the same size |
| rfc_port_if.c | irrelevant | 1,324 | identical on KOR, and every USA function has the same size |
| port_api.c | irrelevant | 80 | identical on KOR, and every USA function has the same size |

### vf (13), dropped from the build

`RVL_SDK/vf/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| pf_file.c | irrelevant | 14,004 | identical on KOR, and every USA function has the same size |
| pf_path.c | irrelevant | 10,352 | identical on KOR, and every USA function has the same size; 1 TODO/FIXME |
| pf_entry_iterator.c | irrelevant | 8,132 | identical on KOR, and every USA function has the same size |
| pf_entry.c | irrelevant | 6,996 | identical on KOR, and every USA function has the same size |
| pf_volume.c | irrelevant | 6,104 | identical on KOR, and every USA function has the same size |
| pf_driver.c | irrelevant | 2,792 | identical on KOR, and every USA function has the same size |
| d_hash.c | irrelevant | 1,664 | identical on KOR, and every USA function has the same size |
| pf_str.c | irrelevant | 1,332 | identical on KOR, and every USA function has the same size |
| pf_cluster.c | irrelevant | 1,184 | identical on KOR, and every USA function has the same size |
| pdm_dskmng.c | irrelevant | 548 | identical on KOR, and every USA function has the same size |
| pf_fopen.c | irrelevant | 180 | identical on KOR, and every USA function has the same size |
| pf_attach.c | irrelevant | 148 | identical on KOR, and every USA function has the same size |
| pf_remove.c | irrelevant | 80 | identical on KOR, and every USA function has the same size |

### os (10)

`RVL_SDK/os/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| OSExec.c | replaced | 8,756 | identical on KOR; 7 functions differ on USA, the .cpp has 30 version switches; 1 inline assembly |
| OSThread.c | replaced | 5,984 | identical on KOR, and every USA function has the same size |
| OSFatal.c | replaced | 3,108 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |
| OSContext.c | replaced | 2,484 | identical on KOR, and every USA function has the same size; 13 inline assembly |
| OSPlayTime.c | replaced | 2,200 | identical on KOR, and every USA function has the same size |
| OSStateTM.c | replaced | 1,672 | identical on KOR; 1 function differs on USA, the .cpp has 10 version switches |
| OSTime.c | replaced | 1,044 | identical on KOR, and every USA function has the same size; 2 inline assembly |
| OSUtf.c | replaced | 568 | identical on KOR, and every USA function has the same size |
| OSNet.c | replaced | 180 | identical on KOR, and every USA function has the same size |
| OSLaunch.c | replaced | 0 | no address range on the USA disc, so it may not be linked there; identical on KOR |

### dvd (5)

`RVL_SDK/dvd/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| dvd.c | replaced | 19,728 | identical on KOR, and every USA function has the same size; 1 function with no body found: `StampCommand` |
| dvdfs.c | replaced | 3,444 | identical on KOR, and every USA function has the same size |
| dvdDeviceError.c | replaced | 664 | identical on KOR, and every USA function has the same size |
| dvdqueue.c | replaced | 600 | identical on KOR, and every USA function has the same size |
| dvdFatal.c | replaced | 344 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |

### RVLFaceLib (4), dropped from the build

`RVLFaceLib/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| RFL_Model.c | irrelevant | 8,104 | identical on KOR, and every USA function has the same size |
| RFL_NANDAccess.c | irrelevant | 7,092 | identical on KOR, and every USA function has the same size |
| RFL_System.c | irrelevant | 2,492 | identical on KOR, and every USA function has the same size |
| RFL_Icon.c | irrelevant | 1,508 | identical on KOR, and every USA function has the same size |

### syn (4)

`RVL_SDK/syn/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| synctrl.c | replaced | 1,736 | matches no version; **no source file** |
| syn.c | replaced | 948 | matches no version; **no source file** |
| synvoice.c | replaced | 20 | matches no version; **no source file** |
| synmix.c | replaced | 0 | no address range on the USA disc, so it may not be linked there; matches no version; **no source file** |

### MSL_C (3)

`MSL_C/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| extras.c | replaced | 336 | identical on KOR; 1 function differs on USA, **but the .cpp has no version switch** (a header may) |
| locale.c | replaced | 0 | no address range on the USA disc, so it may not be linked there; matches no version |
| wctype.c | replaced | 0 | no address range on the USA disc, so it may not be linked there; identical on KOR |

### mem (3)

`RVL_SDK/mem/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| mem_heapCommon.c | replaced | 1,132 | identical on KOR, and every USA function has the same size |
| mem_list.c | replaced | 276 | identical on KOR, and every USA function has the same size |
| mem_allocator.c | replaced | 84 | identical on KOR, and every USA function has the same size |

### Runtime.PPCEABI.H (2)

`Runtime/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| NMWException.cpp | replaced | 944 | identical on KOR, and every USA function has the same size |
| __init_cpp_exceptions.cpp | replaced | 112 | identical on KOR, and every USA function has the same size; 1 inline assembly |

### gx (2)

`RVL_SDK/gx/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| GXFifo.c | replaced | 3,240 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch; also JPN |
| GXDisplayList.c | replaced | 464 | identical on KOR; 2 functions differ on USA, the .cpp has 2 version switches; also JPN |

### nwc24 (2), dropped from the build

`RVL_SDK/nwc24/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| NWC24Manage.c | irrelevant | 912 | identical on KOR, and every USA function has the same size |
| NWC24Ipc.c | irrelevant | 372 | identical on KOR, and every USA function has the same size |

### sc (2)

`RVL_SDK/sc/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| scsystem.c | replaced | 6,500 | identical on KOR, and every USA function has the same size |
| scapi_prdinfo.c | replaced | 628 | identical on KOR, and every USA function has the same size |

### NDEV (1), dropped from the build

`NDEV/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| DebuggerDriver.c | irrelevant | 820 | identical on KOR, and every USA function has the same size |

### arc (1)

`RVL_SDK/arc/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| arc.c | replaced | 2,424 | identical on KOR, and every USA function has the same size |

### ax (1)

`RVL_SDK/ax/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| AXAlloc.c | replaced | 412 | identical on KOR; 1 function differs on USA, the .cpp has 1 version switch |

### axfx (1)

`RVL_SDK/axfx/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| AXFXReverbHiExp.c | replaced | 3,548 | matches no version |

### dsp (1)

`RVL_SDK/dsp/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| dsp_task.c | replaced | 964 | identical on KOR, and every USA function has the same size |

### kpad (1)

`RVL_SDK/kpad/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| KPAD.c | replaced | 12,864 | identical on KOR; 6 functions differ on USA, the .cpp has 2 version switches; also JPN, PAL; links a decomp.me scratch |

### mix (1)

`RVL_SDK/mix/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| mix.c | replaced | 24 | matches no version; **no source file** |

### mtx (1)

`RVL_SDK/mtx/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| mtx.c | replaced | 2,400 | matches no version; 13 inline assembly |

### net (1), dropped from the build

`RVL_SDK/net/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| NETVersion.c | irrelevant | 0 | no address range on the USA disc, so it may not be linked there; matches no version |

### seq (1)

`RVL_SDK/seq/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| seq.c | replaced | 1,176 | matches no version; **no source file** |

### si (1)

`RVL_SDK/si/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| SIBios.c | replaced | 4,104 | matches no version |

### vi (1)

`RVL_SDK/vi/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| vi3in1.c | replaced | 5,828 | matches no version |

### wpad (1), dropped from the build

`RVL_SDK/wpad/`

| object | risk | USA code, bytes | script's note |
|---|---|---|---|
| WPAD.c | irrelevant | 30,696 | identical on KOR, and every USA function has the same size; also PAL |

<!-- nonmatching.py: end -->
