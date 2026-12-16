# On a Linux desktop

## Index

* [The program](#the-program)
  * [Run it on a desktop](#run-it-on-a-desktop)
  * [Run it on a Steam Deck](#run-it-on-a-steam-deck)
  * [What it runs](#what-it-runs)
  * [The cost probes and what they export](#the-cost-probes-and-what-they-export)
  * [Build it](#build-it)
  * [What it asks of the system](#what-it-asks-of-the-system)
* [Where it leaves its report](#where-it-leaves-its-report)

## The program

`desktop/` is Amberlith's desktop frontend ([Frontends](Frontends.md)): one x86-64 program, run from a terminal with
no window, whose code holds the engine and the libc and clocks families' cases, the same C the NRO runs
(`source/portable.txt`), and the cost probes Android shares (`source/soccost.c`). `linux.mk` builds it for Linux:
`desktop/frontend.c`, the frontend, which a desktop of another system shares, and `desktop/linux.c`, what Linux gives
it (the data home, the machine's names, the Vulkan loader's name). Its side of `source/platform.h` is the host
build's, `source/platform_host.c`: a PC's log, sockets and clocks.

The release's `amberlith-linux-x86_64-<version>` is linked against glibc 2.31's symbols, so it runs on that glibc and
every later one, and asks for x86-64-v2 at most (SSE4.2 and POPCNT, every x86-64 processor since 2009). It links
nothing but the C library: the Vulkan loader is opened when the cost probes run, and its absence is a skip that names
it.

### Run it on a desktop

```sh
gh release download nightly -R scarletnx/amberlith -p 'amberlith-linux-x86_64-*'
sha256sum -c amberlith-linux-x86_64-*.sha256          # the program's name, then OK
chmod +x amberlith-linux-x86_64-<version>
./amberlith-linux-x86_64-<version> quick all
```

`<version>` is the one in the file's name (a nightly's has its commit after it too, [Releases](Releases.md)).

The words after the program are the mode file's ([The mode file](ModeFile.md)), in any order: `quick all` runs every
family the program has that needs nobody, a family's name runs that family, `quick costonly` the cost probes alone and
`quick costboth` the cost probes first, then the rest. The program writes them to the mode file first, as Android's
launcher does, so a launch after a crash with no words goes on with the same run ([When the program ends in the
middle](Crashes.md)); with no words it reads the file as it is. Its last lines are the four counts and where the
report is. `-h` prints how to call it; any other word that starts with `-` is refused, named, and nothing runs.

A run asks for no window and none opens; its standard output is every line of the report, as the host build's is.

### Run it on a Steam Deck

The Deck's SteamOS has the glibc and the Vulkan loader the program asks for, so it needs nothing installed:

1. Hold the power button, and choose **Switch to Desktop**.
2. Open **Konsole** (the application launcher, then System).
3. Download `amberlith-linux-x86_64-<version>` from [the release](https://github.com/scarletnx/amberlith/releases/latest)
   or [nightly](https://github.com/scarletnx/amberlith/releases/tag/nightly) with the browser, into `~/Downloads`,
   then in Konsole:

```sh
cd ~/Downloads
chmod +x amberlith-linux-x86_64-<version>
./amberlith-linux-x86_64-<version> quick all
./amberlith-linux-x86_64-<version> quick costonly
```

The report is then under `~/.local/share/amberlith/runs/<build>/`, and a cost run's export beside it
([below](#the-cost-probes-and-what-they-export)). **Return to Gaming Mode** on the desktop goes back.

### What it runs

The judge first, always, every reference included; then the libc family whole: libc, the C library alone (glibc);
system, its threads and its clock; socket, sockets on loopback ([libc](families/Libc.md)). Then the clocks family over
the C library's clocks, `clock_gettime(CLOCK_MONOTONIC)`, `CLOCK_REALTIME` and `time()`, as the host build lists them
([clocks](families/Clocks.md)). Those are what `quick all` runs.

The pace family is the cost probes, `soccost`, which run only when named or in the cost mode, as on Android: a family
that times the machine wants it doing nothing else. A family the program does not have (pad, audio, graphics and the
rest) is named in the mode line as not in this build and skipped. The program names as many cores as the machine has
online ([The cores](Frontends.md#the-cores)).

### The cost probes and what they export

`source/soccost.c`, Android's too, with the desktop's machine:

| case | what it measures |
|---|---|
| the counter and `clock_gettime` | the time-stamp counter's read (RDTSC) and a `clock_gettime` |
| a cluster's ALU, NEON, branch and CAS | A64 code: skipped on x86-64, the reason naming the xspe model that prices the processor's instructions |
| a cluster's caches and memory | a pointer chase at 16 KiB to 32 MiB and streams of 16 MiB, on a core of each cluster the cpufreq files make |
| a cacheline between two cores | the round trip of one line between two cores of a cluster, and between clusters |
| Vulkan | an empty submit and its fence, uploads and readbacks of 64 KiB and 1 MiB through a cached staging buffer, a compute dispatch checked exactly, and the GPU's own time of a copy, a fill and a dispatch, as xspe's `tools/vkcost` times one: timestamps around eight commands, less an empty pair's |
| storage | a file of 1 MiB in the run's folder, written and synced, read back, and read at random by 4 KiB |
| the kernel's waits | a futex, a pipe, epoll over an eventfd, and an mmap's page fault |

The Vulkan device is the first discrete GPU, else the first integrated one, else the first (vkcost's choice), and a
note names it, its vendorID and deviceID, and whether its queue has timestamps. The run's folder then holds:

- `cost_profile.json`: every metric with its runs and its median, and the models below;
- `xspe-cost-<slug>.lisp`, which loads into xspe's `core` package: the CPU's props go to the x86 cost model the
  processor's core takes, as `XSPE_COST_CPU=auto` takes it (its CPUID family and model, the core name `-march=native`
  gives them, and the model xspe's `cmake/costauto.cmake` maps that name to: `znver2` on a Steam Deck); the GPU's
  props, and the vkcost fits as `defvkcost` holds them, go to the model xspe's own table gives the Vulkan device
  (`src/isa/vk/gpus.lisp`, asked when the file loads: `vangogh` on a Steam Deck). A fit replaces the model's for that
  command and group, and keeps the model's other metric. A model the build has not loaded is named on standard
  output, with the build's own, and not patched;
- `vkcost/fits.csv`, the same fits as vkcost's `fit.py` writes them, which xspe's `costgen --vkcost` reads.

### Build it

```sh
make -f linux.mk                 # build-linux/amberlith, with zig on the PATH (or ZIG=/path/to/zig)
make -f linux.mk check           # no glibc symbol newer than GLIBC (2.31)
make -f linux.mk CC=cc GLIBC=    # this machine's compiler and C library, for this machine alone
```

`zig cc -target x86_64-linux-gnu.2.31` links the program against glibc 2.31's symbols from any machine, with no older
system to build on. The Vulkan headers come from `VULKAN_INCLUDE` (`/usr/include`), through a folder of their own, so
no other header of the building machine's C library is read. The CI builds with zig 0.17.1, held to its SHA-256, and
the runner's Vulkan headers, checks the glibc it asks for, runs `quick all` on the runner, and the release carries the
program ([Releases](Releases.md)). The program is C11 (`-std=c11 -Wall -Wextra -Werror`), as the host build is.

### What it asks of the system

| what | where from | without it |
|---|---|---|
| glibc 2.31 or later | the system | the program does not start, and the loader names the symbol |
| a data home | `XDG_DATA_HOME`, an absolute path; else `$HOME/.local/share` | a relative `XDG_DATA_HOME` is refused, named, and the data home used is named; with neither the run does not start |
| the Vulkan loader | `libvulkan.so.1`, opened by the cost probes | the Vulkan case is a skip that names what `dlopen` answered |
| the cpufreq files | `/sys/devices/system/cpu/cpu*/cpufreq` | the cores are one cluster |

## Where it leaves its report

`<data home>/amberlith/`, as on the console's card ([The report](Report.md#where-a-run-leaves-its-report)): `mode`,
the crash list, `last-run`, and `runs/<build>/report.jsonl`, with a cost run's `cost_profile.json`,
`xspe-cost-<slug>.lisp` and `vkcost/fits.csv` beside it. The root is at most 160 characters; a longer one is refused,
with its length.
