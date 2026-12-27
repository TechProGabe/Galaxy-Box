# Threads

How the game's threads run (card S04). Code: `src/sdk/os/`. Tests: `python3 tests/os/test_os.py`.

## Decision: the Wii's scheduler, in software

The Wii has one CPU and a strict rule: the most important ready thread runs, until it waits or an interrupt wakes a more
important one. Threads of the same priority don't take turns. The game relies on it, mostly without locks.

The Xbox's kernel doesn't give that by itself. It shares time between equal threads, raises priorities after waits, and
XAPI has 7 levels where the Wii has 32. So the kernel doesn't choose. `sched.cpp` follows the Wii's rules, as Petari's
`OSThread.c` has them:

- Each game thread has a kernel thread. All but one stand at their own gate, a kernel event.
- "Interrupts off" is one lock. A thread that gives up the CPU hands the lock to the next one, so nothing gets in between.
- `OSDisableInterrupts` and `OSRestoreInterrupts` don't call the kernel when nobody else wants the lock.
- An interrupted thread goes to the end of its queue, as on the Wii.

Outside the lock, a thread may read only what belongs to itself. `current` and `running` can change between two instructions,
so `OSGetCurrentThread` finds a game thread by its kernel thread.

An interrupt can wake a more important thread while another is in the middle of its work. The interrupted one isn't
suspended, because it may hold a lock inside the kernel or Direct3D that the new one needs. Its kernel priority drops by one
instead. **It can go on only while the new thread waits inside the kernel, and only up to its next OS call.** That gives one rule:

> A game thread doesn't wait inside the kernel for anything that takes long. Start the read, the flip or the GPU wait, then use
> `OSSleepThread` or a message queue, and let a line (below) wake it.

## Threads

Priority 0 is the most important. All stacks are in the ledger as `system.stack_*`.

| thread | priority | Wii stack, KB | ours, KB | does |
|---|---|---|---|---|
| main | 16 | 256 | 256 (F02's line) | the game's frame |
| panic (`JUTException`) | 0 | 16 | 16 | sleeps unless the game panics |
| worker, two (`FunctionAsyncExecutor`) | 1 | 64 | 64 each | long jobs. Change their own priority: 17 to build or destroy a scene, 14 for loading at the start |
| audio (`JASAudioThread`) | 2 | 32 | 32 | the sequencer |
| ARAM (`JKRAram`) | 3 | 48 | 16 | copies to sound memory |
| audio files (`JASDvd`) | 5 | 32 | 16 | reads for the sound system |
| unpack (`JKRDecomp`) | 7 | 16 | 16 | decompression |
| ARAM stream (`JKRAramStream`) | 8 | 16 | 16 | files straight to sound memory |
| files (`FileLoader`), saves (`NANDManager`) | 13 | 32 | 32 each | |
| draw sync (`DrawSyncManager`) | 15 | 32 | 16 | GPU markers |
| interrupts (ours) | | | 16 | alarms and lines |

The thread that sends Wii mail (priority 18) isn't built (D09). A thread that isn't in `stack_sizes[]` in `sched.cpp` stops the
game with a message. Give it a line there and one in the ledger.

A Win32 thread can't use memory of the caller as its stack, so ours come from `CreateThread`, with an unmapped page below. Three
patches keep the game from allocating stacks it wouldn't use. `gxb_os_stack()` gives the most bytes each has used.

What relies on the order:

- The worker builds a scene at 17, so it runs only while main (16) waits for the next frame. Main also suspends and resumes it
  (`GameScene.cpp`, `ScenarioSelectScene`).
- JSystem uses "interrupts off" as its lock, in 94 places.
- `MR::ProhibitSchedulerAndInterrupts` expects that nobody else runs.
- `AudSystemWrapper` suspends itself and expects to stop right there.

## Interrupts: alarms and lines

`interrupt.h` is for the cards that own the drive, sound, video and the GPU.

| called from | use |
|---|---|
| a kernel callback, where nothing may wait (vertical blank, a DPC) | `gxb_os_line_connect` once, then `gxb_os_line_raise` |
| any other thread that isn't the game's | `gxb_os_interrupt`, or one OS call by itself |

Alarm handlers and lines run on the interrupt thread, with interrupts off. No game thread runs meanwhile, and
`OSGetCurrentThread()` is the interrupted one. What a handler wakes starts when it returns. A handler must be short, and may
use every OS call that doesn't wait. One that waits stops the game with a message. `DrawSyncManager::drawSyncCallback` sends
with `OS_MESSAGE_BLOCK`: fine as long as its queue has room.

Late periodic alarms skip beats, as on the Wii.

For the vertical blank that means:

- Direct3D's callback only counts and raises a line. It makes no OS call.
- The line runs the game's retrace callbacks and wakes whoever waits in `VIWaitForRetrace`, which is an `OSSleepThread`. Raised
  twice before it runs, a line runs once, so it compares counts.
- In a line: no Direct3D, no files, no waiting, no mutex. The stack is 16 KB.
- Main doesn't wait inside Direct3D for the vertical blank or the GPU. It would keep the CPU by the Wii's rules, and the worker
  that builds a scene at 17 would never run.

## Different from the Wii, on purpose

- A thread that ends while it holds mutexes wakes everyone who waits for them. The Wii loses some.
- `OSSetAlarm` on an alarm that is already set moves it. On the Wii that breaks the list.
- `OSCancelThread` on a thread that was interrupted in the middle of its work stops the game with a message. It would go on for
  a moment with memory the caller is about to free. The game only cancels threads that wait.
- `OSEnableInterrupts` inside a handler does nothing.
- A thread that suspends and resumes itself with the scheduler off, then waits, leaves the ready list first. The Wii's lists
  break. The game doesn't do it.
- **A loop that waits for an interrupt** needs a function of the system's in it, or a `volatile`. The game's own code has neither, because its compiler
  called small functions again each time. Ours reads such a value once: `MainLoopFramework::exchangeXfb_triple()` waited so for the shown buffer to change,
  and the game stood still for good when a picture followed another within one blank, as after the settings were written. It calls `VIWaitForRetrace()`
  now, and `tools/checks/run.py forever` finds loops of this kind in the finished program.
- **A loop that waits for another thread** must sleep in it too, which that check can't see. The game has two, in the thread that makes a scene:
  `MR::waitEndChangeArchivePlayer()`, for Luigi's files in place of Mario's, and `GameScene::init()`, for the stage's sounds. On the Wii they are interrupted
  whenever the main thread has something to do. Here the interrupted thread goes on beside the main one, with the same kernel priority once it was
  let go on, and takes its time. On the made-up console the main thread never got any while it held the lock, and no stage started with Luigi.
  What it costs on a console nobody has measured. Both call `VIWaitForRetrace()` now. Checked by the step `way` of `tests/console/run.py`.

## Time

`OSGetTime` counts the Wii's 60.75 MHz on `gxb_time_ns()`. The date comes from the console's clock, in local time, once at the start.

## Tests

`tests/os/test_os.py` runs random scripts of ten threads twice, on Petari's real `OSThread.c`, `OSMutex.c` and `OSMessage.c` and on
ours, and compares every thread's state after every step. It does so in three ways, because a computer can't stand in for the
Xbox's kernel: normal, forced (a signal stops the interrupted thread) and loose (it runs on until its next OS call, the
worst the Xbox can do). A shaken build pauses at random before the scheduler reads or writes a shared word, so gaps of two
instructions show on any computer. `test_os.cpp` covers alarms, sleeping, inheritance, interrupts from other threads and the calendar.

Only a console can show: that kernel priorities 7, 8 and 14 without boosts behave as described, how much of each stack is used,
how late alarms are, and what the date is.
