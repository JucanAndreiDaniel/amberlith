# On the PS3

## Index

* [The program and its package](#the-program-and-its-package)
  * [Build it](#build-it)
  * [What the frontend gives itself](#what-the-frontend-gives-itself)
  * [Its C library](#its-c-library)
  * [Run it](#run-it)
  * [Its screens](#its-screens)
  * [What it runs](#what-it-runs)
  * [Its cores](#its-cores)
  * [Hardware cost calibration](#hardware-cost-calibration)
  * [Its disc](#its-disc)
* [Where it leaves its report](#where-it-leaves-its-report)
* [Other PS3 test programs](#other-ps3-test-programs)

## The program and its package

`ps3/` is Amberlith's PS3 frontend ([Frontends](Frontends.md)): one PPU program, built with PSL1GHT, whose code holds
the engine and the libc family's cases, the same C the NRO runs (`source/portable.txt`). `ps3.mk` makes it three ways:
`amberlith.elf`, with its symbols, for a debugger; `amberlith.self`, the SELF a console with custom firmware, a loader
such as ps3load and an emulator start; and `amberlith.pkg`, the package that installs it on the home menu as
`AMBR00001`, with its `PARAM.SFO` (`ps3/sfo.xml`) and its cover (`ps3/ICON0.PNG`, from `make icon`). Every machine
that runs it writes the same report, so a case that passes on the console and fails in an emulator names something the
emulator does differently.

The PS3 is the first machine Amberlith runs on whose processor is big-endian: the Cell's PPU, a 64-bit PowerPC, with
`long` and pointers of 64 bits and a `long double` that is a `double`. A case that reads the bytes of a value it did not
write as bytes answers differently there, which is the engine's to fix, never the machine's.

### Build it

```sh
export PS3DEV=$HOME/ps3dev            # where ps3dev's release is unpacked
make -f ps3.mk                        # build-ps3/amberlith.self and build-ps3/amberlith.pkg
```

It needs the PPU's toolchain and PSL1GHT, both in ps3dev's prebuilt release, which unpacks in a folder of the user's
with no root. The CI builds with its nightly of 2026-11-16 (`nightly-2026-11-16`, `ps3dev-linux-X64.tar.gz`), held to
the release's SHA-256: ps3toolchain's nightly of 2026-10-11, with GCC 13.2.0, binutils 2.42 and newlib 1.20.0 for the
PPU; PSL1GHT at `dd4e8c9`; ps3libraries at `f671e11` (its `build.txt` names each). The way the CI installs it:

```sh
curl -sSfL -o ps3dev.tar.gz \
  https://github.com/ps3dev/ps3dev/releases/download/nightly-2026-11-16/ps3dev-linux-X64.tar.gz
echo "1d4a518cd0afc05dd75246d71ca016d8f8aa918ba3ec452ba92b865137afe054  ps3dev.tar.gz" | sha256sum -c -
tar xzf ps3dev.tar.gz                 # ./ps3dev
export PS3DEV=$PWD/ps3dev
```

Its tools for the host (`make_self`, `sprxlinker`, `pkg`) link libelf, GMP, OpenSSL's libcrypto and zlib from the
system. C only, in C23 as GCC 13 names it (`-std=gnu2x -Wall -Wextra -Werror`), GNU's for PSL1GHT's headers, which
write inline assembly with `asm`, and which the build takes as the system's (`-isystem`); the engine's C11 compiles
unchanged under it. The build names itself from `VERSION` and git as the NRO's does ([Versions](Versions.md)), so a
report's folder is the commit's.

### What the frontend gives itself

Four things PSL1GHT and lv2 give a program differently from the other machines, which the frontend sets itself:

- **C99's size formats.** PSL1GHT's newlib is built without them, as VitaSDK's is: `%zu` prints its letters and
  leaves the arguments out of step. `newlib/printf.c`, the Vita's too, wraps the printf family (`--wrap` in `ps3.mk`)
  and makes each `z`, `j` and `t` an `l`, the width of `size_t`, `intmax_t` and `ptrdiff_t` there.
- **The POSIX clock.** PSL1GHT's newlib has no `clock_gettime` and no `nanosleep`. `ps3/libc.c` gives both over lv2's
  own calls, as its `gettimeofday` and `usleep` already are: `CLOCK_REALTIME` from `sys_time_get_current_time`,
  `CLOCK_MONOTONIC` from the time since the system started (`sys_time_get_system_time`, in microseconds), and the
  sleep from `sys_timer_usleep`, rounded up to the microsecond. `ps3/libc.h`, put before every source (`-include`),
  declares them, and declares `struct timeval` before PSL1GHT's `sys/socket.h` names it.
- **A larger main thread's stack.** lv2 gives the main thread the stack the program's process parameters ask for, in
  bytes: `SYS_PROCESS_PARAM` in `ps3/frontend.c` asks for 1 MiB (`0x100000`), the most there is, which the judge's
  journal and launch cases need, one of their frames 337 KiB on the PPU. PSL1GHT's `SYS_PROCESS_SPAWN_STACK_SIZE_1M`
  (`0x70`) is no size to lv2: a console given it made the stack 64 KiB, and the program ended at its first frame of 58
  KiB; an emulator that reads it as 1 MiB hides that. `ps3.mk` refuses an ELF whose `.sys_proc_param` asks for
  anything but `0x00100000`, and each launch notes the stack lv2 gave, and says when it is less.
- **A folder for temporary files.** The support suite writes its checks under `TMPDIR`; the frontend makes
  `tmp` in its root and names it there.

### Its C library

PSL1GHT's newlib is 1.20.0 (ps3dev's release), and two of its answers are not the ones the libc suite asks of other
libraries. Both are the library's own, the same on every console: derived from newlib 1.20's source and ps3dev's
`newlib.h` and `libm.a`, and, on xspe's PS3 kit, the same interpreted as recompiled (xspe#389). No console ran them
yet.

- **No C99 formats.** Its `newlib.h` leaves `_WANT_IO_C99_FORMATS` undefined, so `%F` is a conversion it does not know:
  it prints `F` and takes no argument, and each conversion after it reads the argument before its own (`%f|%f|%F|%f`
  of an infinity, its negative, an infinity and a NaN prints `inf|-inf|F|inf`). The snprintf case leaves `%F` out
  wherever newlib is built so (VitaSDK's too) and its line says so, on a pass too.
- **libm is mathfp.** Its `sin` and `cos` are newlib's `libm/mathfp/s_sine.c` (`lib_a-s_sine.o`, with no fdlibm
  kernel beside it), which takes the argument down by one double pi: sin(1.0) comes out 24 ulp from its correctly
  rounded value and cos(10.0) 25. The libm case holds the two to mathfp's own bits (`MATH_MATHFP` in
  `source/libcmath.h`, which `tools/libc-math.py` computes by running `s_sine.c` in doubles, with a fused multiply-add
  where the object has `fmadd`), so any distance from them is the machine's; its line says the bound, on a pass too.

### Run it

- On a console with custom firmware: install `amberlith.pkg` from the package manager and open Amberlith from the
  home menu, or send `amberlith.self` with ps3load.
- In xspe (scarletnx/xspe): `kit --no-gpu --deterministic --fs-root DIR --tty tty.log amberlith.self`, the mode file at
  `DIR/dev_hdd0/game/AMBR00001/USRDIR/mode`. A quick run draws nothing, so `--no-gpu` runs it whole; a detailed one
  shows its screens with the GPU on (`--headless --dump-frames DIR` writes each flip). PSL1GHT makes
  its heap of lv2's `sys_mmapper` calls, which an emulator has to give before the program can open a file: without
  them every line still goes to the TTY.
- In another emulator that installs a package or boots a SELF: as on the console. The report lands in the emulator's
  own `dev_hdd0`.

### Its screens

A detailed run, which is what a launch with no mode file is, shows the screens every frontend shares
([Frontends](Frontends.md#what-a-frontend-gives-it)) on the TV: the start screen, which begins the run by itself after
10 seconds or with Start; the running screen, with the step, the case, the counts and the time; and the results once
the report is closed, which leave by themselves 10 seconds after the last press. A run left in the middle asks first
whether to go on. A quick run is a script's, and draws nothing.

`ps3/screen.c` is the PS3's half: the RSX scanning out a frame the PPU composes, 1280 by 720, centred on the mode the
video output is in (a smaller mode gets no screens, and the report says why), and the first pad, its buttons in the
console's names:

| PS3 | Screens | Does |
|---|---|---|
| Cross | A | choose, open |
| Circle | B | back; on the running screen, cancel the run |
| Square | X | the crash list on the start screen, a case's pictures in the results |
| Triangle | Y | |
| Start | Plus | begin the run |
| Select | Minus | leave the results |
| L2, R2 | ZL, ZR | the failure before, the next |

The start screen has no tabs: the PS3 has no browser. The running screen is drawn between cases, by the run's thread,
never inside a timed interval; a thread beside it, on the PPU's other hardware thread, keeps it moving inside a long
case, as on the console. The XMB's quit is lv2's: it ends the program, and the next launch goes on with the run
from its journal, as after any end.

### What it runs

The judge first, always, every reference included; then the libc family whole: libc, the C library alone (PSL1GHT's
newlib); system, PSL1GHT's threads (its pthreads over lv2's) and the clock above; socket, the network module's sockets
on loopback, brought up by `netInitialize` ([libc](families/Libc.md)). Then the clocks family
([clocks](families/Clocks.md)): the time base, lv2's system and current time and the C library's clocks, counted
against the RSX's vertical blanks (`gcmGetVBlankCount`), for which the family brings the display up as the screens do,
at the rate of the mode the video output is in. Then the PS3's own suites over its cores ([Its cores](#its-cores)):
ppu and spu in the cpu family, lv2 in the kernel family, and prx there too: a library of the firmware's own,
the resolution converter, loaded through cellSysmodule as a game loads it ([kernel](families/Kernel.md#prx)). Its RSX through PSL1GHT's `rsx` library, as the Vita's gxm
suite asks its GPU, is the next.

The PPU is in order: it waits on what a desktop core hides. In PSL1GHT's newlib `floor` is a call of about 100 ns,
`hypot` 400 ns and `log2` 240 ns, a conversion between an integer and a double goes through memory (12 to 16 ns), and a
division takes 26 ns. The Wimsy references made 2.4 billion floors and ceilings, and took 40 to 50 times the host
build's time there; they now round with `source/roundref.h` and work out once what every tile shares, with every image
and verdict the same bit for bit ([Adding a case](AddingACase.md#the-judge-and-its-reference-check)). A whole run on a
console (HEN 4.92) takes about 18 minutes, 16 of them the Wimsy references': `the heavy levels' crowd` 358 s, where it
took 476 s, and `level 2 as asked` 53 s, where it took 88 s.

### Its cores

The Cell runs a program on the PPU's two hardware threads at once, and on the six SPUs lv2 gives it, so the
frontend names two cores (`cores` in its `RunnerFrontend`, [The cores](Frontends.md#the-cores)): every case the
engine can share out is shared over two threads, and the Wimsy references deal their rows of tiles to both, each
image and verdict the one thread's. The reference rasteriser works in doubles and its state is past an SPU's 256
KiB, so it stays on the PPU's two threads; the SPUs get Wimsy's whole-number work, its texels.

Three suites ask what only these processors answer, each case through two PPU threads or a group of six SPU threads,
and each wait with a time limit, after which the case says what came back instead of hanging:

- **ppu** (cpu family): lwarx and stwcx. add both hardware threads' increments to one word, none lost, and ldarx
  and stdcx. to one doubleword; a store of the other thread to the reserved 128-byte granule makes the store
  conditional fail, and with no store it takes; a reader that sees the writer's flag (lwsync before it, isync after
  the read) reads the data stored before it. The waits read the time base with mftb, never a system call, which
  may lose a reservation. From the Power ISA's Book II, and a console's run: `console`.
- **spu** (cpu family): six SPU threads of one group (`ps3/spu/amberlith_spu.c`, built by ps3dev's spu-gcc and
  embedded in the SELF) each move their share of main memory by DMA and change every word; read the PPU's words
  from their inbound mailbox (the PPU keeps no more than four unread), and from their first signal notification
  register, in order; have the fourth of
  four words that wait unread in an inbound mailbox replaced by a fifth, which lv2's sys_spu_thread_write_spu_mb
  takes at once with no error, as the raw SPU_In_Mbox write does (a console's answer, HEN 4.92 on 2026-12-06, and
  RPCS3's; the case first expected busy, 0x8001000a, which the console never said, and still tells that and a write
  that blocks apart; its line says `console`); add to one word with
  getllar and putllc while the PPU adds to it with lwarx and stwcx., none lost; and work out their rows of Wimsy's
  floor texels with the PPU's own code (`source/wimsytexel.c`), which must give the PPU's. From the Cell Broadband
  Engine Architecture. Then the SPU's own instructions, each alone in a stub (`ps3/spu/spu_ops.S`), on
  rows of operands the PPU hands every thread: the masks, gathers and sums, the quadword shifts and rotates by a
  register and by an immediate, the indirect branches' targets, links and conditions, and the halt instructions
  whose condition does not hold; and how a group's join says it ended ([the processor](families/Cpu.md)). From
  the Synergistic Processor Unit Instruction Set Architecture, version 1.2, and lv2's documented calls, each
  answer a console's too: `console`.
- **lv2** (kernel family): lv2's own calls between the two PPU threads, not PSL1GHT's pthreads over them: a mutex
  keeps both threads' increments whole and says busy (0x8001000a) to a try while the other holds it; a condition
  variable hands each of a producer's items to its consumer in order; a semaphore counts the other thread's posts, a
  wait takes one and a try at nought is busy; an event queue brings each of the other thread's events, its data
  whole, in order. From lv2's documented calls, and a console's run: `console`.

A console (HEN 4.92) ran the three suites on 2026-12-06 and gave every answer but one, the fifth word's, which
was put right; their lines say `console` since.

The mode word `deterministic` asks for one thread of one core, so every case of the three skips itself, reason
`asked`: their question is the second thread or another processor.

### Hardware cost calibration

The **cellcost** suite (`ps3/cellcost.c`, in the `pace` family) measures real-hardware Cell/SPU/RSX
latencies and bandwidths using five interleaved runs timed with the 79.8 MHz `mftb` timebase and
the SPU decrementer, with bit-exact output checks and bounded timeout guards on every SPU and RSX
wait:

- PPU tiny scalar control (128 B) and `sys_time_get_timebase_frequency` calibration;
- SPU inbound mailbox round-trip and 128 B MFC DMA offload latency (wall vs SPU decrementer);
- 1x SPE 16 KiB single-MFC DMA round-trip and 64 KiB SIMD SAXPY vs PPU VMX;
- 6x SPE 2 MiB double-buffered 64 KiB ping-pong XDR streaming vs PPU VMX (L2-thrashing baseline);
- RSX NV0039 64 KiB local-to-local copy and 256x256 clear vs direct uncached PPU 64 KiB GDDR3
  readback and writeback.

A mode file containing `quick pace` runs `cellcost` alone in under a second so users can capture
calibration data without waiting for the software reference suite; `notime` skips every timed case
with reason `asked`, and `deterministic` skips the SPU cases. Alongside structured `"type":"metric"`
and `"type":"case"` lines in `report.jsonl`, the suite writes two sanitised files directly into the
run folder (hardware metrics only, with no local paths, serials, MACs or IP addresses):

- `cost_profile.json`: structured medians, bandwidths and all five individual samples;
- `xspe-cost-ps3-cell.lisp`: a directly-deployable calibration overlay for xspe's `CELL-PPU`,
  `CELL-SPU` and `RSX-NV47` cost models and bufplan `:rates`.

On a host machine, `tools/xspe-cost-export.py` converts any Amberlith `report.jsonl` (PS3
`cellcost`, Android `adreno`/`mali`, or `pace-*`) into the same drop-in `xspe-cost-<slug>.lisp` and
`cost_profile.json` pair.

### Its disc

```sh
make -f ps3.mk disc        # build-ps3/amberlith.iso, with xorriso
python3 tools/disc-check.py ps3 build-ps3/amberlith.iso build-ps3/amberlith.self
```

An ISO 9660 image with a Joliet tree, as a game's disc is, volume `PS3VOLUME`, holding `PS3_GAME/PARAM.SFO`, the
package's with `CATEGORY` `DG`, a disc game's, its cover `PS3_GAME/ICON0.PNG`, and `PS3_GAME/USRDIR/EBOOT.BIN`, the
SELF ps3load takes. Its dates are the commit's (`SOURCE_DATE_EPOCH`), so a commit makes the same image again. It has no
`PS3_DISC.SFB` and nothing of a pressed disc's own: an emulator boots it (`kit build-ps3/amberlith.iso`, which reads a
disc's `PARAM.SFO` and boots its `EBOOT.BIN`), a console's drive does not. `tools/disc-check.py` reads it back: the
primary volume descriptor, `PARAM.SFO` as an SFO of category `DG`, and `EBOOT.BIN`, which must be the SELF byte for
byte. Each release carries it as `amberlith-ps3-<version>.iso` ([Releases](Releases.md)).

## Where it leaves its report

`/dev_hdd0/game/AMBR00001/USRDIR/`, the folder its package installs, laid out as `sdmc:/amberlith/` is on the Switch
([The report](Report.md)): the mode file, the crash list and `runs/<commit>/report.jsonl`; the frontend makes the
folders when a SELF started on its own finds them missing. Every line also goes to lv2's TTY (`sys_tty_write`, channel
0), which a debugging console's tools and an emulator print.

## Other PS3 test programs

Homebrew that checks a console's hardware, read for what the PS3's suites may take: their checks and the answers a
console gave them. None is part of the build; each keeps its own licence.

| program | licence | what it checks | for Amberlith |
|---|---|---|---|
| [PS3 System Diagnostics](https://github.com/Calyps0man/RSX_Diagnostics) (was RSX Diagnostics) | GPL-2.0-or-later, the PSPSDK's parts BSD | the RSX self-test: each RSX command alone, then pixels read back from clears, coordinates, vertex colours, texturing, blending, depth, alpha test, stencil, the shader combiners and image scaling; VRAM patterns and bandwidth; Cell to RSX DMA (IOIF); SPU local store and DMA; video output and EDID | the RSX suite that comes next ([What it runs](#what-it-runs)): its checks, and its findings on two consoles |
| [TEE PS3 Benchmark](https://github.com/TheErsysEnding/TEE-PS3-Benchmark) | MIT | the PPU, the six SPUs, RAM and the RSX under full load, every result checked; `docs/PSL1GHT-NOTES.md`, PSL1GHT and RSX facts found on a console | timed cases; its notes on the RSX (a flip resets its 3D state; an F_X32 surface with Z16 hangs it) |
| [PS3 Health](https://github.com/lucasdaddiego/ps3-health) | MIT | the drive's SMART and self-tests through lv2's ATA commands, Cell and RSX temperatures under load, XDR, GDDR3 and SPU local store patterns, pads and sixaxis, video and audio outputs, the network and the clock | lv2's storage and system calls, the memory and SPU checks |

