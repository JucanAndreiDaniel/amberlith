# Frontends

## Index

* [What the engine is](#what-the-engine-is)
* [What a frontend gives it](#what-a-frontend-gives-it)
  * [The cores](#the-cores)
* [The frontends there are](#the-frontends-there-are)
* [A new frontend](#a-new-frontend)

One program, built for each machine it asks: the NRO for the console, an ExeFS for the Switch 2, the APK for
Android, the VPK for the Vita, the 3DSX for the 3DS, the NDS for the DS, the ROM for the GBA, the eboot.bin for the PS4, the SELF and its package for the PS3, the ELF for the PS2, the EXE for the PS1, the DOL for the GameCube, a program for a Linux desktop, the host build for a PC. Each build is a frontend around one engine, and every frontend writes the same report, so a report from a
machine and one from its emulator compare line by line ([The report](Report.md)).

## What the engine is

Portable C, the same sources in every build (`source/portable.txt` lists them):

- **the report** (`report.c`): each case's line, the notes, the summary; every line to a file and to the machine's
  log, and synced before the next case starts;
- **the journal and the crash list** (`journal.c`): where a run is, so a crash costs one case and the next launch
  goes on after it ([When the program ends in the middle](Crashes.md));
- **the mode file** (`mode.c`): the words that choose the families ([The mode file](ModeFile.md));
- **the cores** (`cores.c`): a case's work spread over the threads a frontend's machine runs at once, each part on
  a thread of its own, and on the run's own thread, part after part, under the mode word `deterministic`
  ([The cores](#the-cores));
- **the run** (`runner.c`): the mode file read, the run's folder made, the journal of the run before read and the
  plan made from it, the steps run in their order with the journal written between them, the summary, and
  `AMBERLITH DONE` on the log;
- **the judge** (selfcheck, support, reference) and the references the cases are held to;
- **the cases every frontend runs**: the libc family's suites, the C library and what it asks of the system
  ([libc](families/Libc.md)).

The engine uses no drawing and no network of its own, a thread of its own only for a share of a case's work on a
frontend that names its cores, and the heap only to keep a detailed run's cases
for its screens. It writes files with stdio; a machine with no file system gets its report on the log alone.

## What a frontend gives it

`source/platform.h` is all the engine asks of a machine beyond its C library:

| What | Required | Console | Android | Vita | 3DS | DS | GBA | PS4 | PS3 | PS2 | PS1 | GameCube | Host, and the Linux desktop's |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `PlatformLog`, the machine's log | yes | the debug string service | logcat, tag `amberlith` | the kernel's `sceClibPrintf` | the kernel's debug string, `svcOutputDebugString` | no$gba's debug port (`nocashWrite`) | mGBA's debug registers, and the cartridge's SRAM | standard output, which the system's log takes | lv2's TTY, `sys_tty_write` | the EE's serial port (`sio_write`) | the BIOS's TTY, `putchar` A(3Ch) | the expansion interface's UART, and a USB Gecko in slot B | standard output |
| `PlatformLogIsStandardOutput`, whether a case can read the log back | yes | no | no | no | no | no | no | no | no | no | no | no | yes |
| `PlatformSocketsOpen`, for the socket suite | when it runs that suite | bsd (`socketInitializeDefault`) | nothing to bring up | no: not among its steps | soc:U (`socInit`, with a buffer of its own) | no: not among its steps | no: no network | nothing to bring up: libkernel's own calls | the network module (`netInitialize`) | no: not among its steps | no: no network | no: not among its steps | nothing to bring up |
| `PlatformClocksOf`, the time sources and the vertical blank for the clocks family | when it runs that family | `CNTPCT_EL0`, `svcGetSystemTick`, the C library's clocks and nn::time's two; vi's vsync event | not yet | not yet | the system tick, osGetTime, the C library's clocks; GSP's VBlank0 event | calico's tick, timers 0 and 1 chained, the C library's clocks; DISPSTAT's V-Blank flag | timers 0 and 1 chained, 2 and 3 by their prescalers; DISPSTAT's V-Blank flag | the C library's clocks, the time-stamp counter, libkernel's process time and its counter; no vertical blank yet | the time base, lv2's system and current time, the C library's clocks; gcmGetVBlankCount | timers 1 and 0, ps2sdk's system time, the core's Count, the C library's clocks; the GS's VSINT | root counters 2 and 0; counter 1, set to nought at each vertical blank | the time base, the C library's clocks; the video interface's retrace interrupt | the C library's clocks and `time()`; no display |
| `PlatformSurface*`, a surface to draw into and read back | when it runs a drawing suite of the engine's | no: its graphics family is deko3d's own | not yet | no: its gxm suite is its own | no | no | no | no | no | no | no | no | no |

Files, time and threads come from the C library itself: stdio, `clock_gettime` and pthreads, which newlib on the
consoles, bionic and glibc all have; PSL1GHT's newlib lacks the clock, which the PS3's frontend gives over lv2
([On the PS3](PS3.md#what-the-frontend-gives-itself)). A suite that needs one of them is a step only a frontend whose
machine has it lists: the system suite needs threads and a clock, the socket suite sockets.

The rest is the frontend's own code, around the runner's calls (`runner.h`):

- a `RunnerFrontend`: the root folder (the mode file, the crash list, `runs/` and `baseline/` go under it), the
  version, the build and the hash, its steps in their order, the families they make up, and of those the ones that
  run only when the mode file names them, what it writes into the report after each step (the console notes
  what the SDK's own code answered in it, [The hooks mode](Hooks.md)), and its machine's cores
  ([The cores](#the-cores));
- its own suites: the console's are its processor, deko3d, its services; Android's its Java framework, JNI, GLES and
  bionic's own;
- its screens, when it has a display: a `ScreenBackend` (`source/screens.h`), which is a frame to compose into and a
  way to show it, its pad in the screens' names (`SCREEN_PAD_A` and the rest), a clock, and when it has them a touch
  screen, a lock and a thread beside the run's. `source/screens.c` runs every screen on it the same way on every
  machine: the one that asks whether to go on with a run left in the middle, the start screen, the running screen
  and the results after the report is closed; `source/ui.c` composes their frames and decides each step. The
  console's backend is in `source/viewer.c`, beside its browser, the mod's in `mod/screen.c`, the PS3's in
  `ps3/screen.c`. A frontend without a display runs as a quick run does, and a quick run draws nothing anywhere.

### The cores

A program on these machines runs on several cores at once, sharing memory, locks and caches, so a run that keeps
to one thread asks a machine, and its emulator, less than its programs do. A frontend names the threads its machine
runs at once for a program, a core's hardware threads counted each (`cores` in its `RunnerFrontend`), and by default
every case runs on them:

- work the engine can share out is shared out (`CoresRun` in `source/cores.h`, up to `CORES_MAX` parts, each on a
  pthread): the Wimsy reference deals a frame's rows of tiles to the parts in turn, each part with its own tile,
  held model and triangle, and its lines are held to the answers one thread gives, so threads that give another
  frame fail them;
- the frontend's own suites ask what only several cores can answer: two threads after one counter, a lock one
  holds while the other asks, another processor's memory.

The mode word `deterministic` makes a run one thread of one core, for a run that must repeat exactly
([The mode file](ModeFile.md)): shared work is done on the run's own thread, part after part, and a case whose
question is a second thread or another processor skips itself, reason `asked` (`CoresDeterministic`). It is never
the default. A frontend that names no cores spreads nothing: its cases run on the threads they always had, and the
word changes nothing there, which its report says. The host build names four, so every pull request's build checks the split.
The PS3 names two, the PPU's hardware threads, and its own suites ask them and the six SPUs
([On the PS3](PS3.md#its-cores)). The PS4 names those the system lets the program run on, as it answers
([On the PS4](PS4.md#its-cores)). The Linux desktop names the CPUs online.

## The frontends there are

| Frontend | Source | Root | Families |
|---|---|---|---|
| The console (NRO) | `source/main.c`, `source/platform_switch.c` | `sdmc:/amberlith` | judge and cpu always; graphics, fs, net when no word names one; pad, kernel, pace, display, video, audio, service, game, libc, clocks and music when named |
| Android (APK) | `android/src/main/cpp/frontend.c`, `platform_android.c`, the Java in `android/src/main/java`, `source/soccost.c` | the app's external files, `amberlith/` | judge always; libc, graphics, net, jni and framework when no word names one; pace (the cost probes) when named or in the cost mode ([On Android](Android.md)) |
| The Switch 2 (ExeFS) | `ounce/frontend.c`, `source/platform_switch.c` | `sdmc:/amberlith` | judge always; nvn (the `nvn` and `nvn2` suites) when no word names one; the Switch's cpu, kernel, display and service when named, for a runtime whose Switch 2 machine is its own ([The probe as a Switch 2 program](Ounce.md)) |
| A mod of a game (`subsdk9`) | `mod/frontend.c`, `mod/start.c`, `mod/platform.c`, `mod/screen.c` | `sdmc:/amberlith` | the judge's selfcheck and support always; nvn (the `mod` suite and the `nvn` suite's looked up way, on the game's own driver) when no word names one; game and demo when named: the fractal zooms and the game family's game level through the game's NVN, the scene, the other levels and the other demos listed as skipped ([The probe as a mod of a game](Mod.md)) |
| The Vita (VPK) | `vita/frontend.c`, `vita/platform_vita.c`, `vita/gxm.c` | `ux0:data/amberlith` | judge always; libc and graphics (the `gxm` suite) when no word names one ([On the Vita](Vita.md)) |
| The 3DS (3DSX) | `3ds/frontend.c`, `3ds/platform_3ds.c`, `3ds/ctrsvc.c` | `sdmc:/amberlith` | judge always; libc (the libc, system and socket suites) and clocks when no word names one; kernel (ctr-svc) when its word does ([On the 3DS](3DS.md)) |
| The DS (NDS) | `nds/frontend.c`, `nds/platform_nds.c` | `/amberlith` on the card's FAT | judge always, with the libc and clocks families' references alone; libc (the libc and system suites) and clocks when no word names one ([On the DS](DS.md)) |
| The GBA (ROM) | `gba/frontend.c`, `gba/platform_gba.c` | none: the report on mGBA's log and in the cartridge's SRAM | the report alone, its mode `quick libc graphics clocks` compiled in: the judge's selfcheck and the references of its suites, then the libc suite, graphics' gbavideo suite and clocks ([On the GBA](GBA.md)) |
| The PS4 (eboot.bin) | `ps4/frontend.c`, `ps4/platform_ps4.c` | `/data/amberlith` | judge always; libc (the libc, system and socket suites) and clocks when no word names one ([On the PS4](PS4.md)) |
| The PS3 (SELF, PKG) | `ps3/frontend.c`, `ps3/platform_ps3.c`, `ps3/libc.c`, `ps3/screen.c` | `/dev_hdd0/game/AMBR00001/USRDIR` | judge always; libc (the libc, system and socket suites) and clocks when no word names one ([On the PS3](PS3.md)) |
| The PS2 (ELF) | `ps2/frontend.c`, `ps2/platform_ps2.c` | `mc0:/AMBERLITH` on the memory card | judge always, with the libc and clocks families' references and ps2autotests' alone; libc (the libc and system suites), clocks, cpu (the ps2autotests suite) and kernel (the ps2autotests-kernel and iop suites) when no word names one ([On the PS2](PS2.md)) |
| The PS1 (EXE) | `ps1/frontend.c`, `ps1/platform_ps1.c`, `ps1/posix.c`, `ps1/start.S` | none: the report on the BIOS's TTY | the report alone, its mode `quick libc clocks cpu` compiled in: the judge's selfcheck and the references of its suites, then the libc suite, clocks and the ported programs of ps1-tests ([On the PS1](PS1.md)) |
| The GameCube (DOL) | `gc/frontend.c`, `gc/platform_gc.c`, `gc/gccpu/`, `gc/gcoea/`, `gc/gchw/` | none: the report on the expansion interface's UART | the report alone, its mode `quick libc clocks cpu kernel` compiled in: the judge's selfcheck and the references of its suites, then the libc and system suites, clocks, and the Gekko's and the console's own suites, gccpu, gcoea and gchw ([On the GameCube](GameCube.md)) |
| A Linux desktop (x86-64) | `desktop/frontend.c`, `desktop/linux.c`, `source/platform_host.c`, `source/soccost.c` | `$XDG_DATA_HOME/amberlith`, or `~/.local/share/amberlith` | judge always; libc (the libc, system and socket suites) and clocks when no word names one; pace (the cost probes, `soccost`) when named or in the cost mode ([On a Linux desktop](Linux.md)) |
| Host | `source/host_main.c`, `source/platform_host.c` | none: `amberlith-host-report.jsonl` where it runs | the judge, the libc family and clocks, every time ([Build](Build.md#the-host-build)) |

The console runs the libc family only when a word names it, so a run that names no family reports what it did
before the family existed.

## A new frontend

1. A build that compiles `source/portable.txt` with its compiler, `-std=c11 -Wall -Wextra -Werror` or a later
   standard (the Vita's `vita.mk`, the 3DS's `3ds.mk` and the PS4's `ps4.mk` take `-std=c23`, the DS's `nds.mk`, the GBA's `gba.mk`,
   the PS2's `ps2.mk`, the PS1's `ps1.mk` and the GameCube's `gc.mk` `-std=gnu23` for their libraries' headers, the PS3's `ps3.mk` GCC
   13's `-std=gnu2x` for PSL1GHT's, the engine unchanged under them, [On the Vita](Vita.md)), and its own
   sources beside them, and names its build as the Makefile does (`AMBERLITH_VERSION`, `AMBERLITH_BUILD`,
   `AMBERLITH_HASH`, [Versions](Versions.md)).
2. `platform_<name>.c` with `PlatformLog`, `PlatformError`, and the sockets and the surface for the suites it runs.
3. A `RunnerFrontend` and an entry that calls the runner in order: `RunnerInit`, `RunnerModeFromFile`,
   `RunnerPlan`, `RunnerModeAtStart`, `RunnerOpen`, `RunnerBeginJournal` for a new run, `RunnerApplyMode`,
   `RunnerSteps`, `RunnerFinish`. Android's `frontend.c` is the shortest one to copy. A machine with no files for
   the journal calls the report alone instead: `ReportOpen`, its steps, `ReportSummary` and `AMBERLITH DONE` on the
   log, as the GBA's `frontend.c` does.
4. Its steps: the judge's three first, then the libc family's suites its machine can run, then its own. A machine
   whose memory cannot hold every family's reference runs those of its own suites as its reference step
   ([On the DS](DS.md#what-fits-in-its-memory)).
5. A job in `.github/workflows/build.yml` that builds it, and its line in this document and in
   [Releases](Releases.md).
