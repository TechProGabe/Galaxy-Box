# Cards

The lead session hands these out and ticks them when they land on `dev` ([how](swarm.md)). **Needs** must be ticked first. **OWNER** steps need Gabe.

## F. Foundation

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☑ | **F01** | `setup.py` and `build.py` with pinned hashes for Windows, Mac and Linux, our own mirror release, a shared cache folder, and `ci.yml` that builds the [proven example](toolchain.md) into an XBE | `tools/{setup,build}.py`, `tools/pins.json`, `.github/workflows/ci.yml` | - | Actions uploads an XBE; a changed hash fails the job |
| ☑ | **F02** | Build system (CMake + Ninja), map file, 64 MB flag, first XBE on a console showing U01. Built and on `dev`; waiting for **OWNER** to run [first-boot.md](first-boot.md) | `CMakeLists.txt`, `cmake/`, `src/hw/main.cpp` | F01, U01 | Boots on a real console from the dashboard and writes `boot.log` *On the owner's console, 2026-12-26: boots from the dashboard and writes `boot.log`* |
| ☑ | **F03** | CI checks listed in [toolchain.md](toolchain.md): data and key scan, banned calls, SSE2 scan, `.eh_frame`, size budget, stub list | `tools/checks/` | F01 | Each check has a test that makes it fail |
| ☑ | **F04** | Release workflow: zip with XBE, icon, prep page and notes; the page makes the ISO. License notices of the crates compiled into the prep page | `.github/workflows/release.yml`, `tools/package.py` | F02, P08 | A tag makes a complete release *Built; it has never run on GitHub. Before the first release, the owner decides: the repository public or the source beside the release. Every XBE has our own picture in its header now, as the owner wanted, and no path or signature; one is still to be started on a console* |
| ☐ | **F05** | Pages workflow for the prep tool | `.github/workflows/pages.yml` | P07 | Page is live, or skipped with a clear message while private |
| ☐ | **F06** | Mac and Windows development: CI jobs for both, `deploy.py` (done, H06), fresh-computer setup guide. **OWNER** tries it on one of each | `docs/dev-setup.md`, `tools/deploy.py`, `.github/workflows/dev-hosts.yml` | F01, F02 | Same XBE from all three systems, or the difference is explained; no security settings changed |

## D. Decomp to x86

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☑ | **D01** | `tools/petari.py` sync, export and check, cloning from the shared cache | `tools/petari.py` | - | Clean round trip on an empty and a real patch |
| ☑ | **D02** | Header shims 1 to 7 from [toolchain.md](toolchain.md), built with RXDK clang | `port/patches/{include,libs}/`, `include/gxb/compat.h` | D01, F01 | All files in `Game`, `JSystem` and `nw4r` parse, or are listed with a reason |
| ☑ | **D03** | Shift-JIS string literals at build time | `tools/sjis.py` | D02 | A test shows byte-identical strings to a Shift-JIS compiler |
| ☑ | **D04** | Plain C for all PowerPC assembly: math, animation, matrices, and every helper in "Math helpers with no body" in [nonmatching.md](nonmatching.md) | `port/patches/**/{MathUtil,JMath,J3D*}*`, `port/patches/**/JGeometry/`, `src/math/` | D02 | Host tests against reference math, including zero and denormal input |
| ☑ | **D05** | Link the whole game with stubs for every missing SDK call; each stub logs its name once. Write the missing `forceOutsideScreenEdge` and fix `JKRDvdRipper.cpp:237` ([nonmatching.md](nonmatching.md)). Compile `layout_asserts.cpp` with `-DGXB_GAME_BUILD` at `-O2`; add `-fno-strict-bool` to the game flags | `src/sdk/stubs.cpp`, `cmake/petari.cmake` | D02, D03, D04 | Links under 7.5 MB; stub list committed |
| ☑ | **D06** | Load the three `main.dol` tables from the pack: `programdata/storyprogresstable.bcsv`, `powerstarnumtable.bcsv`, `errormessagearchive.arc` | `port/patches/src/Game/System/` | D05, P05 | No generated `assets/*.hpp` needed |
| ☑ | **D07** | Struct size and offset checks for every type read from disc; bit-field order on x86, including run-time types also read as whole words ([list](nonmatching.md)), and `JMapInfo`'s `bool*` getter, which must read the column's own width | `src/port/layout_asserts.cpp` | D02 | Compile-time checks for all pack types |
| ☑ | **D08** | List the 587 objects that don't match on the USA build, with a risk note each (many differ only by region); review the 30 riskiest | `docs/nonmatching.md` | D01 | List and review notes |
| ☐ | **D09** | Remove or stub Mii, mail, message board, HOME menu, banner, battery and Remote warnings. The pack has no `HomeButton2/`, `ModuleData/`, `LayoutData/HomeButton.arc` or `MiiFaceDatabase.arc`: take them off `StationedFileInfo.cpp`'s list and out of the code that loads them | `src/port/wii_stubs/`, `port/patches/src/Game/{NWC24,NPC}/Mii*` | D05 | File select works with built-in icons only. *Built; the run itself comes with G06* |

## P. Prep tool

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☑ | **P01** | Rust workspace, pack writer and reader, format spec as code, CLI | `prep/core/src/pack/`, `prep/cli/` | - | Same input gives the same bytes on Linux, Mac and Windows runners |
| ☑ | **P02** | Disc readers: RVZ, extracted folder, ISO and WBFS with the user's key; validation and messages. **OWNER** makes the manifest | `prep/core/src/disc/`, `prep/manifest/` | - | Made-up discs in every format; each failure has its message |
| ☑ | **P03** | Archive, Yaz0 and table converters, and the rule that unknown types are errors | `prep/core/src/conv/{rarc,yaz0,bcsv,mod}.rs` | P01 | Round-trip tests |
| ☑ | **P04** | Textures: all GX formats to NV2A formats, swizzle, mips, resize, exceptions, quality score | `prep/core/src/conv/tex/` | P01 | Decoded output compared with a reference decoder |
| ☑ | **P05** | Models to NV2A buffers; animation formats; `main.dol` data | `prep/core/src/conv/j3d/`, `.../dol.rs` | P03, P04, G02 | Made-up model matches a reference vertex stream |
| ☑ | **P06** | Collision, particles, text, layouts, fonts, cameras, movies | `prep/core/src/conv/{kcl,jpc,bmg,lyt,font,cam,thp}.rs` | P03 | A test per type |
| ☑ | **P07** | The page: drop, check, pick, progress, done. WASM and workers inside one HTML file | `prep/web/` | P01, P02 | Playwright run from `file://` with zero network requests |
| ☐ | **P08** | Writing 2 GB and more in Chrome and Edge; split downloads for Safari and Firefox; test on a default-settings Mac and PC. **OWNER** confirms. Turn on the Xbox ISO choice (`prep/core/src/xiso/`). | `prep/web/src/save/` | P07 | No security prompt on either system; memory stays under 1 GB. *Built and measured in Chromium, Firefox and WebKit: at most 814 MB. Since December 27 the page carries Galaxy-Box itself and makes one finished folder; the owner's disc took 82 seconds in the released Chrome and gave the pack that is on their console. The owner did all of it on a Mac on December 27, from an .iso through Dolphin to a folder with the right files. Waiting for the owner: a PC, and starting the Xbox ISO on a console. The same page as a website is ready and turned off until the first release ([release.md](release.md#the-website))* |
| ☐ | **P09** | `census` report. Also the list of files the prep tool leaves out on purpose (HOME menu, Mii faces), so a real disc doesn't stop on them. For each bank and wave file the converted bytes, number of waves and longest wave, and the sum per stage against the room for samples (A04) | `prep/core/src/census/` | P02, P03 | Counts only; **OWNER** runs it and commits the report. *Built; waiting for the owner: `gxprep census <dump> census.md`* |
| ☑ | **P10** | Sound: banks, sequences, samples to Xbox ADPCM with loops, streams. Sequences are copied unchanged, big-endian | `prep/core/src/conv/snd/` | P03, A01 | Loop test: no click above a set level |
| ☑ | **P11** | Xbox ISO output that includes `default.xbe` | `prep/core/src/xiso/` | P01 | Image lists correctly in `xdvdfs` |
| ☑ | **P12** | The real disc: every file type on it converts or is left out for a reason; the list of its files | `prep/core/`, `prep/manifest/` | P01, P09 | `gxprep census` on the owner's disc: no errors |

## S. System layer

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☐ | **S01** | Log, crash and hang handler, watchdog, one-sector black box | `src/hw/{log,crash,watchdog}.cpp`, `tools/sym.py` | F02 | A forced crash gives a readable stack. *Built; waiting for the owner: crashes and hangs in [first-boot.md](first-boot.md)* |
| ☐ | **S02** | Clock, display check, code repair, our own `QueryPerformanceCounter`, real CPU and bus speed ([how others do it](boot-safety.md)) | `src/hw/{clock,code_repair}.cpp` | F02 | 20% skew test passes; correct speed on an overclocked console (**OWNER**). *Built; waiting for the owner: [the clock](first-boot.md#later-the-clock-s02)* |
| ☐ | **S03** | 64 MB hold, contiguous arena, cache-mode test, `JKRHeap` on top, memory report; settle the pointer top-bit assumptions in [nonmatching.md](nonmatching.md) | `src/hw/mem.cpp`, `include/gxb/mem.h` | F02 | 128 MB console reports 64; cache-mode results in `decisions.md`. *Built; waiting for the owner: memory tests in [first-boot.md](first-boot.md)* |
| ☑ | **S04** | Threads, mutexes, message queues, alarms (`OS*`). Every thread starts in `gxb_crash_guard` and calls `gxb_float_mode_set()` first | `src/sdk/os/` | S02, D05 | Host stress test, priority order kept |
| ☐ | **S05** | Pack reader, async reads, quick and full checks, error screens; a pack flag for files inside archives, so their table entries (about 0.5 MB, a guess) can be dropped at boot. `gxb_watchdog_loading(1)` and `(0)` around loads, `gxb_watchdog_progress()` per chunk in long checks | `src/hw/pack.cpp`, `src/port/boot_check.cpp` | P01, S01 | Bad packs each give the right screen; full check over 90% of raw drive speed. *Built; waiting for the owner: the made-up pack in [first-boot.md](first-boot.md)* |
| ☑ | **S06** | `DVD*`, archives and `FileRipper` on the pack; **first boot into game code**. Fill `rt_gpu_address` in every texture record, those inside `.jpc` and `.brfnt` files too. Move the archive list structs out of `layout_asserts.cpp` into the header that reads them. Try it on `gxfixture --size stage`. The pack's files lie beside `default.xbe`. The same watchdog calls around loads. Waiting for the disc: sleep with an `OS*` call and wake with a line, never wait in the kernel ([threads.md](threads.md)). Try G07's font check on the real fonts first: it is strict (`src/sdk/layout/check.cpp`) | `src/sdk/dvd/`, `port/patches/src/Game/System/File*` | S03, S04, S05, D05, P03 | Reaches the logo scene without drawing. *On the owner's console, 2026-12-26: the game itself, from the logo to the first planet* |
| ☐ | **S07** | Saves: NAND calls to `E:\UDATA`, in four copies, each save written over an old one ([boot-safety.md](boot-safety.md), "Saves"); save icon. | `src/sdk/nand/` | S06 | Power cut at any step keeps the old save. *Built; waiting for the owner, once the game can save: saves in [first-boot.md](first-boot.md)* |
| ☐ | **S08** | Video modes, frame pacing, two steps per draw. Direct3D allows one vertical blank callback: it must also call `gxb_clock_vblank`. Read the clock once a frame. `gxb_watchdog_frame()` per picture shown; then `gxb_watchdog_loading(1)` before the game starts can go. The Remote's sample count takes one `GameSystem::update` per sixtieth of a second (`kStepsPerSecond` in `src/sdk/wpad/remote.h`) | `src/hw/video.cpp`, `src/port/frame.cpp` | S02, D05 | 60 steps a second at any draw rate. *Built; waiting for the owner: video modes in [first-boot.md](first-boot.md)* |
| ☐ | **S09** | A whole-number division by 0 goes on, as on the Wii (0, or -1 if the number divided is below 0; the same for `0x80000000 / -1`), instead of ending in a crash report. In the exception handler, for the game's code only; each place is logged once. The game does this: `JPADynamicsBlock.cpp:71` divided by 0 with every sphere of particles. Our own code still stops | `src/hw/crash.cpp` | S01 | Every form of `div` and `idiv` tested, on the made-up console too. *Built; waiting for the owner: crash test, White + L, in [first-boot.md](first-boot.md)* |
| ☐ | **S10** | Chip errors, a starved log and softmod resets are reported; the last nine logs are kept; a test starts every kind of build from its entry | `src/hw/{chip_error,watchdog,log}.cpp`, `tests/boot/` | S01 | No stop without a report. *Built; waiting for the owner: the start, the time for moving the logs and the line after a softmod reset* |

## M. Memory

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☐ | **M01** | Measure every heap in every scene, in the host build with the real pack. **OWNER** runs it | `src/port/mem_census.cpp`, `reports/memory.md` | H02, S06 | Real numbers replace the estimates in [memory.md](memory.md) |
| ☐ | **M02** | Heap sizes and layout from M01; overflow says what and where. Starting sizes are in [memory.md](memory.md), from S03 | `port/patches/**/HeapMemoryWatcher*` | M01 | All small scenes load on 64 MB |
| ☐ | **M03** | Split always-loaded data: per character, per scene. Patches the same file list as D09. `stationed.gddr` has 2,081,280 bytes free: the Wii's three frame buffers are no longer allocated. Whatever frees converted textures or meshes one at a time must call `gxb_gpu_let_go` or `gxbBlockLetGo` first | `port/patches/**/Stationed*` | M01 | At or under 14 MB |
| ☐ | **M04** | Pool sizes from peaks plus 10%: particles, draw buffers, actors, sound. `GX_FIFO_SIZE` to 0x28000 gives back 352 KB: the GX layer uses 162,816 bytes of the 512 KB block | `port/patches/src/{JSystem,Game}/**` | M01 | 1 MB or more saved, asserts in place |
| ☑ | **M05** | Free GPU data only after the GPU is done with it | `src/hw/gpu_free.cpp` | S03, G03 | 500 scene changes, no growth |
| ☐ | **M06** | LZ4 on or off per type, from drive and CPU timings | `src/hw/lz4.c`, `prep/core/src/pack/lz.rs` | S05 | Load times in `docs/results.md` |
| ☐ | **M10** | The files that are always loaded need 17.4 MB with us and have 9.7 MB: smaller pictures, or loaded when they are needed | `prep/core/src/conv/`, `src/sdk/mem/` | P12 | Fits by `loaded.txt` of the real disc; the look is kept *In: one copy of J3D's changing lists, ready lists of their real size. The letters are packed. With pack version 3 (M11) stationed.gddr has 6.5 MB in use instead of 9.1, stationed.napa 4.7 instead of 6.2, and what they don't use goes to the scenes: the seven tightest scenarios play with a console's memory, each with 5 MB or more free after ten seconds, and in three of them no scene heap's peak grew in three minutes of play. Open: all other scenarios with this pack, and the console* |
| ☐ | **M11** | Lossless savings, by the methods of other ports and by numbers from the disc: effects packed and made when wanted, equal pictures stored once per stage, animations packed or stored tighter. Anything a player could see or feel is the owner's decision | `prep/`, `src/sdk/`, `tools/stage_parts.py` | M10 | Every scenario fits a console; pictures and state hash as before *In: pack version 3 with equal pictures stored once and equal columns of tables once. On the real pack 6,390 pictures from the title, the file select, the pause menu and two stages are the same byte for byte as with version 2. A program from before it refuses the new pack, and the other way round* |
| ☐ | **M07** | Largest scenes under budget | listed per scene | M02, M03, M04, G08 | Every scene keeps 1.5 MB free |
| ☐ | **M08** | Only if M07 fails: disc-backed pages or planet streaming | design first | M07 | Reviewed with Gabe |
| ☑ | **M09** | Memory ledger: every pool, stack and big array with owner, budget and peak; CI check; report compares it with what the console logged | `port/ledger.toml`, `tools/ledger.py` | F01 | CI fails when the sum passes 64.0 MB or a pool isn't listed |

## G. Renderer

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☑ | **G01** | TEV to combiner compiler with pass splitting, and both software models | `src/gx/tev/`, `tests/tev/` | - | Random and census states match within 2/255, or are counted as approximate |
| ☑ | **G02** | Vertex layouts, NV2A vertex and index format spec shared with P05 | `include/gxb/mesh.h`, `docs/mesh-format.md` | - | Reviewed by the P05 agent |
| ☑ | **G03** | Push-buffer back end on RXDK: state and constant cache, draws, fences, buffers, tiling check, wait-time log. Implement `src/sdk/gx/backend.h`: `gx_set_driver` and `gx_set_target` before the game's `GXInit`, `gx_poll()` every frame, `GXFlush()` before and `gx_state_lost()` after other GPU use | `src/nv2a/` | F02 | Spinning textured model at 480 on a console. *On the owner's console, 2026-12-26: graphics test page 1* |
| ☑ | **G04** | Vertex programs: matrices, lights, texture coordinates, fog | `src/gx/vp/`, `tests/vp/` | G02 | Interpreter tests pass; all programs under 136 instructions |
| ☑ | **G05** | GX state API and immediate-mode drawing | `src/sdk/gx/` | G01, G04 | Every GX call the game makes is handled or logged |
| ☑ | **G06** | J3D packets on converted meshes; **title screen**. Its part of [model-format.md](model-format.md): `calcCurrentMtx()` once per new material, `vertices` and `commands` loaded apart | `port/patches/src/JSystem/J3D*` | G03, G05, P05, S06 | Title and file select look right. *On the owner's console, 2026-12-26: title, file select and play* |
| ☐ | **G07** | 2D: J2D, nw4r layouts, text. | `port/patches/src/{nw4r,JSystem/J2D*}`, `src/sdk/layout/` | G05, P06 | All menus readable in 4:3 and 16:9. *Built and tested on made-up menus; real menus need S06 and G06* |
| ☑ | **G08** | Screen-copy pool and `GXCopyTex` | `src/nv2a/targets.cpp` | G03 | Within 1.7 MB; pause blur works. *On the owner's console, 2026-12-26: graphics test page 9, and the pause menu in the game* |
| ☐ | **G09** | Particles (`JParticle`) in batches. `JPABaseShape::makeColorTable` reads one key past the end: test the index first ([prep-tool.md](prep-tool.md)) | `port/patches/src/JSystem/JParticle/` | G05, P06 | 1,000 particles under 2 ms on a console. *Built; the time needs a console and the game's real effects. Estimate: 0.3 to 1.0 ms of computing for 1,000 of most kinds, memory on top; blended particles with random pictures of different sizes are far over* |
| ☐ | **G10** | Bloom, blur, depth of field. No depth copies: quads use the depth test. Sets `ready` for its rows in the table in `settings.cpp` | `src/fx/post/` | G08 | Under 4 ms of GPU time. *Built; the time needs a console. Estimates: 1.3 to 3.6 ms each, never more than one at a time, says the code* |
| ☑ | **G11** | Water family | `src/fx/water/` | G08 | Each type in the renderer doc drawn. *On the owner's console, 2026-12-26: graphics test page 10, no tears* |
| ☑ | **G12** | Shadows with stencil. Constant destination alpha is drawn too | `src/sdk/gx/draw.cpp` | G05 | No leaks; correct on curved ground. *On the owner's console, 2026-12-26: graphics test page 11* |
| ☑ | **G13** | Fur, glass, haze, mirrors, normal maps. One way to bend a picture for models, 2D, particles and the screen, in the GX layer | `src/fx/misc/`, `src/sdk/gx/` | G08 | As in the renderer doc. *On the owner's console, 2026-12-26: graphics test page 12, all cells alike once the bump matrix had the chip's order* |
| ☑ | **G14** | Depth and color reads through visibility tests. Answers arrive two pictures later, in the same step however fast the GPU is | `src/fx/query.cpp` | G03 | No GPU stall. *On the owner's console, 2026-12-26: graphics test page 13* |
| ☑ | **G15** | Movies. THP files stay big-endian: swap everything read | `src/sdk/thp/` | G05, A03 | Full speed with sound in sync. *On the owner's console, 2026-12-26: full speed, 30 pictures a second, no black dashes* |
| ☐ | **G16** | A list on the drive of the programs each stage needed, made while it loads the next time. If first visits hitch: likely states from the materials in the owner's pack, worked out by the prep tool | `src/sdk/gx/shader_list.*`, `src/port/shaders.cpp` | G06 | No hitch over 5 ms on second visit. *Built, no program made on the second visit; waiting for the owner: play a stage twice, in [first-boot.md](first-boot.md)* |

## A. Audio

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☐ | **A01** | Hardware voice test: 64 ADPCM voices with pitch, volume and loops | `src/hw/audio.cpp` | F02 | CPU cost in `docs/results.md`. *Ran on the owner's console: 64 voices 0.67% of the CPU, nothing missing or stuck. The table of results is O01's* |
| ☐ | **A02** | `JASDSPChannel` on hardware voices; sequencer thread and timing. `cmdEnvSet` can point at an envelope inside a sequence, which is big-endian; those from banks are not. Sound memory addresses are offsets below `0x04000000`, never 0. Check that sound transfers see the CPU's cache. Delete `cSilentUntilA02` in `AudSystemWrapper.cpp`: the compiler then shows the six places. `DSPSendCommands2` must call its callback at once, or the sound thread spins forever. `MR::getRemixMelodyNoteNum` needs a real note count | `src/sdk/ax/`, `port/patches/src/JSystem/JAudio2/` | A01, S04, P10 | Title music right in pitch and tempo. *Built; waiting for the owner: sound in [first-boot.md](first-boot.md). Needs the real files to compare with a Wii* |
| ☐ | **A03** | Streams. Blocks as in [audio-format.md](audio-format.md): 2,048-byte borders, stride 10,240 x channels, loops on whole blocks | `src/sdk/ax/stream.cpp` | A01, S05 | No gaps during loads on a stock drive. *Built; waiting for the owner: sound in [first-boot.md](first-boot.md)* |
| ☐ | **A04** | Samples per scene: the game's own banks, and behind them a cache of single waves in 2,857,216 bytes, in [audio.md](audio.md) | `src/sdk/ax/waves.cpp` | A02, M01 | No missing sounds in play. *Built; waiting for the real files: how much each scene needs* |
| ☐ | **A05** | Reverb on the CPU, Remote-speaker sounds from the TV, stuck-chip message. The two rear buses are folded into left and right; high-pass filters are not made, the log says if a file wants one | `src/sdk/ax/reverb.cpp`, `src/sdk/wpad/` | A02 | As in the audio doc. *Built; waiting for the owner: the sound steps in [first-boot.md](first-boot.md); `step_us` of the reverb is the open number* |

## I. Input

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☐ | **I01** | Pads, hot plug, rumble, quit combo. Quit through `GameSystemFunction::requestGoWiiMenu(true)` after `AudWrap::getSystem()->preProcessToReset()`. Report pads through the callback given to `WPADSetConnectCallback`: until then the game shows its "disconnected" pause | `src/hw/pad.cpp` | F02 | Duke, S and a third-party pad. *Built; waiting for the owner: controllers in [first-boot.md](first-boot.md)* |
| ☑ | **I02** | Synthetic Remote and Nunchuk: buttons, stick, spin | `src/sdk/wpad/` | D05, I01 | All game actions reachable |
| ☐ | **I03** | Tilt stages from the stick. Goes in `remote_hooks.tilt`. Sets `ready` for its rows in the table in `settings.cpp` | `src/port/tilt.cpp` | I02 | Ray and ball stages finishable. *Built; waiting for the owner: a ray and a ball stage on the console* |
| ☐ | **I04** | Pointer feel, magnet, menu jumping, player 2. **OWNER** tunes. **Asked for by the owner:** wherever the player doesn't steer Mario (title, file select, pause, menus), the left stick moves the pointer too. Goes in `remote_hooks.pointer` and `remote_players(2)`. Sets `ready` for its rows in the table in `settings.cpp` | `src/port/pointer.cpp` | I02, G07 | Gabe signs off *Built: speed, magnet, hiding after 3 seconds, the D-pad between buttons, player 2; the left stick in menus was tried by nobody yet. Waiting for the owner* |
| ☐ | **I05** | Right stick as camera | `src/port/camera_mode.cpp` | I04 | Selectable, no pointer lockout |

## U. Port UI

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☑ | **U01** | First loading screen, CPU drawn | `src/port/splash_simple.cpp` | - | Draws to a memory buffer in a host test |
| ☐ | **U02** | Settings file | `src/port/settings.cpp` | F02 | Bad files repaired and reported. *Built; waiting for the owner: options in [first-boot.md](first-boot.md)* |
| ☐ | **U03** | Port options, plain version. A credits line for Petari, Nebula, Prime-X and RXDK (`NOTICE`) | `src/port/options/` | U02, I01 | All rows work. *Built; waiting for the owner: options in [first-boot.md](first-boot.md)* |
| ☑ | **U04** | Port options with the game's look; pause menu row | `src/port/options/skin.cpp` | U03, G07 | Looks native beside the pause menu; no game data in the repo *The arrangement is approved by the owner. Pictures with the real files look right: opening over the pause menu, the pages, closing. Not seen on a console yet* |
| ☐ | **U05** | Final loading screen | `src/port/splash/` | G03, U01 | As described; under 1 ms of CPU and 512 KB; all freed *Built, with "TechProGabe Presents..." at the start as the owner wants it, and approved by the owner in films. With music while the files are checked. Open: a look and a listen on the console. **Asked for by the owner, 2026-12-26:** a new picture, a black hole whose disc is the progress, after a drawing they chose from four; branch task/U05-hole. An idea, not planned: the galaxy could go on over the 2.8 s of black after the dive, while the game's logo scene loads, but its memory wouldn't be free then* |
| ☑ | **U06** | Original Xbox button prompts, icon, logo | `assets/`, `tools/make_art.py` | - | Generated by script, original |
| ☑ | **U07** | **Low priority, asked for by the owner:** the game's own prompts show Xbox buttons. Wherever a text or a layout has a picture of the Wii Remote, the Nunchuk or one of their buttons, show the Xbox control that does it, by the table in [controls-and-ui.md](controls-and-ui.md): A stays A, B is the right trigger, shaking is X, and so on. The art is U06's, never the game's, and is put in when the font and the layouts load, so the pack stays as it is. First list every place: button characters in the messages, pictures in layouts, tutorial animations of a Remote. The words around them are U08 | `src/port/prompts.cpp` | U06, G07, I04 | On the title, in the tutorials, signs and menus no Wii control is left in a picture; a line that's replaced isn't longer than its box; the owner has looked at it *2026-12-27: "the Xbox glyphs and conversation changes look great"* |
| ☑ | **U08** | **Low priority, asked for by the owner:** the Xbox is the game's home, and it feels native there. The save messages already say "Xbox"; do the same for every text that names the Wii, its Remote, Nunchuk, menu, memory or a movement such as "shake" or "point at the screen", in every language of the disc. The list comes from a script that runs on the owner's own disc; the repo holds only our own replacement lines, by message name, never the game's text. Also: the game's picture and name, and those of its saves, in the dashboard; the strap and Remote warnings at the start left out or made about the pad; "please reconnect" for a pad that was pulled out; quitting goes back to the dashboard. The owner sees the list of wordings before they go in | `src/port/words.cpp`, `src/port/words/` | U07, S07 | No text on the way through the game names a Wii part; every line fits its box in every language; the owner has approved the list *French and Spanish as a best effort (D-31), checked for width and memory with the real files* |
| ☑ | **U09** | **Asked for by the owner:** picture size and position for TVs that hide the edges: size 85 to 100%, moved left, right, up and down, with a frame to set it by, in the port options and seen at once. The game's own layouts put things up to 40 pixels from the right edge, and the owner's TV hides more than that. Menus, pointer, 3D, movies and the loading screen alike; at 100% the picture stays pixel for pixel as it is. The rows Widescreen (auto, on, off) and Video output are connected too: today they're hidden, and the game only follows the dashboard | `src/nv2a/`, `src/port/settings.cpp`, `src/port/options/` | U03, G08 | At 90% nothing of the frame is cut on the owner's TV, text stays readable, under 1 ms of GPU time *On the owner's console, 2026-12-26: the whole picture fits with the defaults* |
| ☑ | **U10** | **Low priority, asked for by the owner:** a button that skips movies and cutscenes, also at the first time. Ask once more or need a short hold, so that nobody skips by mistake. What a scene does for the story (flags, places, who appears) must still happen; list the scenes where it can't be skipped, with the reason | `src/port/skip.cpp` | G15 | Every movie, and each demo that can be ended safely, ends on the button; the state after it is the same as after watching. *Built, December 27: skipped scenes run fast behind black and are never cut. With the owner's game the opening, the first planet, the first grand star and an ordinary star went the same way in every step as at the usual speed (in the opening the star launcher, which follows the pointer, is off by 0.003 for a while). Waiting for the owner's console, and a boss's scenes*. *2026-12-27: after the owner's test only for the prologue, movies and scenes of 12 s or more; see controls-and-ui.md* |
| ☑ | **U11** | **Asked for by the owner, before the first release:** the list of stages (H08) in normal builds too, hidden behind "Debug mode", without the scripts and the state hash that developer builds have beside it | `src/port/stage_list.cpp`, `src/port/stages_game.cpp`, `tools/checks/` | H08 | A normal build shows nothing of it with the default settings; `tools/checks/run.py developer` still finds the rest. *Done 2026-12-27. The prep page can turn it on too: a box under "Extras" adds `debugmode.txt`* |

## H. Test harness

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☑ | **H01** | 32-bit Linux build of the port layer. Needs `-fshort-wchar` for message text | `src/host/`, `cmake/host.cmake` | D02 | Runs in CI |
| ☑ | **H02** | Game loop in the host build with GX recording. Made-up scene: `gxfixture --size stage` ([README](../tests/fixtures/gen/README.md)) | `tests/console/`, `tools/play.py` | H01, D05, S06 | Boots a made-up scene in CI. Done with `default.xbe` itself on a made-up console, not in the host build |
| ☑ | **H03** | Scripted input and stage select. `GXB_DEVELOPER=1`; the format is in `include/gxb/pad_script.h` | `src/port/autopad.cpp` | I02 | Any stage from a script |
| ☑ | **H04** | State hash and compare tool. On the made-up console, not in the host build | `src/port/statehash.cpp`, `tools/statehash.py` | H02 | Two runs match; an injected change is found. Its cost on a console is still unknown |
| ☑ | **H05** | Made-up pack generator | `tests/fixtures/gen/` | - | No real data; covers every pack type as converters land |
| ☐ | **H06** | Owner scripts: `tools/owner/test.py` builds, lays out, reads the logs and packs them for each test of [first-boot.md](first-boot.md) | `tools/owner/`, `tools/deploy.py` | H02 | One command each on Mac and Windows. *Built; waiting for the owner's first use* |
| ☐ | **H07** | xemu runner and frame dumps for the owner | `tools/xemu/` | F02 | Documented; not in CI |
| ☑ | **H08** | A list of all stages for the owner's tests, in developer builds: choose stage and scenario with the pad, play it, come back to the list. Never writes a save. One line in the log for each stage: time, peaks of the heaps, frame times | `src/port/stage_list.*`, `src/port/autopad*` | H03, U03 | From the list into a stage and back on the made-up console, saves unchanged; the owner has used it *On the owner's console, 2026-12-26: list used, saves switched off as announced* |

## O. Optimization

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☐ | **O01** | Benchmark scenes and results table | `docs/results.md`, `tests/bench/` | H03 | Repeatable within 2% |
| ☐ | **O02** | Flag set from [performance.md](performance.md), ThinLTO at import limit 10. `-fno-signed-zeros` stays off for `src/math`, or say what it changes | `cmake/opt.cmake` | D05 | Table of size and speed per flag |
| ☑ | **O03** | PGO: trained with ten plays of the real files in the made-up console, instead of by the owner on a real one | `src/hw/pgo.cpp`, `port/pgo/` | O02, O13, S01, H03 | Release uses it; gain recorded *([performance.md](performance.md#pgo)); on the console still to be measured* |
| ☐ | **O04** | Devirtualization (links; watch code size), vtable layout, function order | `cmake/opt.cmake` | O02 | Kept only if it helps |
| ☐ | **O05** | Sampling profiler | `src/hw/prof.cpp`, `tools/prof.py` | S01 | Names the top 50 functions. *Built; waiting for the owner: the profiler's steps in [first-boot.md](first-boot.md)* |
| ☐ | **O06** | SSE math kernels | `src/math/sse/` | D04, O05 | State hash unchanged or difference approved |
| ☑ | **O07** | Skip visual work on undrawn steps | `src/port/frame_skip.cpp` | S08, H04 | State hash unchanged. Real stages: the owner plays one script twice, [testing.md](testing.md), "State hash" |
| ☐ | **O08** | Collision and gravity | `port/patches/src/Game/{Map,Gravity}/` | O05, H04 | State hash unchanged |
| ☐ | **O09** | Draw cost. The GPU calls each batch's commands where they lie, shapes outside the picture aren't sent, and registers that don't change cost nothing: the made-up stage draws with 42% of the instructions it took. Merged shapes and recorded models weren't needed | `src/sdk/gx/{draw,hw,stream}.cpp` | G06 | Draw time at or under 7 ms. *Built; waiting for the owner: the graphics test's pages SPINNING MODEL and SKINNED MESH in [first-boot.md](first-boot.md) look as before, then the time in a real stage (O01)* |
| ☐ | **O10** | GPU cost per effect, texture cache use, fill rate. `CaptureScreenDirector` copies the screen in every picture (0.57 ms), also when nobody reads it: copy at the first use. Many overlapping shadow volumes: a pixel budget, nearest first | `src/fx/` | O05, G10, G11 | 28 ms or less on every benchmark |
| ☐ | **O11** | 60 fps mode. Sets `ready` for its rows in the table in `settings.cpp` | `src/port/frame.cpp` | Q04 | Stretch |
| ☐ | **O12** | Fast `memcmp`, `memmove`, `memset`, built without LTO and without SSE | `src/hw/string.c`, `tests/string/` | F02 | Map file shows ours everywhere, D3D8 included; faster on a console at 4 to 4,096 bytes. *Built, `memcpy` too; waiting for the times from a console: Test 2 in [first-boot.md](first-boot.md)* |
| ☐ | **O13** | Profile tool: raw version 11 to 10, merge in Actions, preload flags cleared | `tools/pgo.py`, `tests/pgo/` | F01 | Made-up counts go in and come back out of `llvm-profdata show` |
| ☑ | **O14** | Searches in every step, in instructions a picture in O09's made-up stage: `MR::StageEffect::getMovingSe` 330,000 (72 searches by name, one after the other), `strstr` under `AreaObjContainer::getAreaObj` 184,000, `WPadAcceleration::update` 104,000 to 132,000. Same answers, found faster | `port/patches/src/Game/**` | H04 | State hash unchanged; each a tenth or less |
| ☑ | **O15** | `XanimePlayer::isRun`: Mario asks for animations by name, 82,000 instructions a picture, most of it hashing names that never change. About 260 calls. More of the kind in [performance.md](performance.md) | `port/patches/src/Game/{Animation,Player}/` | O14 | State hash unchanged; a tenth or less |

## Q. Whole game

| | ID | card | owns | needs | done when |
|---|---|---|---|---|---|
| ☐ | **Q01** | M2: title and file select on a console | `reports/m2.md` | G06, G07, A02, S07 | **OWNER** report |
| ☐ | **Q02** | M3: first galaxy, with memory and timing | `reports/m3.md` | Q01, G09, I04, M02 | **Go/no-go with Gabe** |
| ☐ | **Q03** | M4: every stage loads, then plays. Split by galaxy, one card each | `docs/stages.md` | Q02 | All stages ticked |
| ☐ | **Q04** | M5: locked 30, memory, two-hour soak | `reports/m5.md` | Q03, M07, O03, O09, O10 | **OWNER** report on stock, 128 MB and overclocked consoles |
| ☐ | **Q05** | M6: release | `docs/release-notes.md` | Q04, U04, U05, F04 | 1.0 |

## Waves

The earliest wave each card can start in, if everything before it is done.

| wave | cards |
|---|---|
| 1 | D01, F01, G01, G02, H05, P01, P02, U01, U06 |
| 2 | D02, D08, F02, F03, G04, M09, O13, P03, P04, P07, P11 |
| 3 | A01, D03, D04, D07, F05, F06, G03, G05, H01, H07, I01, O12, P05, P06, P08, P09, S01, S02, S03, U02 |
| 4 | D05, F04, G07, G08, G09, G12, G14, M05, O05, P10, S05, U03, U05 |
| 5 | A03, D06, D09, G10, G11, G13, I02, M06, O02, O06, S04, S08, U04 |
| 6 | A02, G15, H03, I03, I04, O04, O10, S06 |
| 7 | A05, G06, H02, I05, O01, O03, S07 |
| 8 | G16, H04, H06, M01, O09, Q01, U07 and U08 (low priority, after everything a level needs) |
| 9 | A04, M02, M03, M04, O07, O08 |
| 10 | M07, Q02 |
| 11 | M08, Q03 |
| 12 | Q04 |
| 13 | O11, Q05 |
