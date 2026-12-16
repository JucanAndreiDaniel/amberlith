# Amberlith
<p align="center">
  <img src="./static/icon.svg" alt="Wimsy as Amberlith, in amber with a test probe" width="200"><br>
  <b>Wimsy as Amberlith</b>
</p>

A test suite for consoles and their emulators, one engine built for each machine: the Switch (an NRO, an ExeFS for
the Switch 2, a mod a game loads), Android, the Vita, the 3DS, the DS, the GBA, the PS4, the PS3, the PS2, the PS1,
the GameCube and a Linux desktop. Every case works out the answer it expects, checks the one it got, and writes it to a report that can be
compared between two machines: a console and an emulator, or two builds of one emulator. No case needs a person to
look at the screen.
Beside its own cases it runs consoles' own test suites, ported, judged by what the console printed
([Autotests](docs/Autotests.md)).

## Quick start

Every machine's build is on [the release](https://github.com/scarletnx/amberlith/releases/latest), and the newest
nightly on [nightly](https://github.com/scarletnx/amberlith/releases/tag/nightly) ([Releases](docs/Releases.md)), each
file with its `.sha256`:

| Machine | Release file | Where it runs | Its page |
|---|---|---|---|
| Switch | `amberlith-<version>.nro` | the SD card's `switch/` folder, from the homebrew menu; or an emulator | [Build](docs/Build.md), [Emulator](docs/Emulator.md) |
| Switch 2 | `amberlith-ounce-<version>.zip` | the ExeFS build ScarletNX runs | [Ounce](docs/Ounce.md) |
| A game's process | `amberlith-mod-<version>.zip` | a module a game loads, its NVN the game's own driver | [Mod](docs/Mod.md) |
| Android | `amberlith-<version>.apk` | a phone, or ScarletNX's Android layer, with Android's own cases | [Android](docs/Android.md) |
| Vita | `amberlith-<version>.vpk` | a Vita, Vita3K, ScarletNX's Vita runtime, with the Vita's GPU cases | [Vita](docs/Vita.md) |
| 3DS | `amberlith-<version>.3dsx` | the Homebrew Launcher, or a 3DS emulator | [3DS](docs/3DS.md) |
| DS | `amberlith-<version>.nds` | a card's menu, or a DS emulator | [DS](docs/DS.md) |
| GBA | `amberlith-<version>.gba` | a flash cartridge, or mGBA; the report read from the log or the save | [GBA](docs/GBA.md) |
| PS4 | `amberlith-ps4-<version>.bin` (its `eboot.bin`) | a loader that starts an `eboot.bin`, or an emulator such as xspe | [PS4](docs/PS4.md) |
| PS3 | `amberlith-<version>.self`, `.pkg`, `amberlith-ps3-<version>.iso` | custom firmware, or an emulator such as xspe; the ISO boots as a disc | [PS3](docs/PS3.md) |
| PS2 | `amberlith-ps2-<version>.elf`, `amberlith-ps2-<version>.iso` | ps2link or a loader, or an emulator; the ISO boots as a disc | [PS2](docs/PS2.md) |
| PS1 | `amberlith-ps1-<version>.exe`, `amberlith-ps1-disc-<version>.zip` (CUE/BIN) | a loader, or an emulator; the CUE boots as a disc | [PS1](docs/PS1.md) |
| GameCube | `amberlith-gc-<version>.dol` | a loader such as Swiss, or an emulator such as xspe | [GameCube](docs/GameCube.md) |
| Linux x86-64 | `amberlith-linux-x86_64-<version>` | a terminal on a desktop with glibc 2.31 or later, a Steam Deck in Desktop Mode among them: `chmod +x` it, then `./amberlith-linux-x86_64-<version> quick all` | [Linux](docs/Linux.md) |

Without a mode file the start screen asks what to run, and its L and R open the browser, where a person runs a suite,
a single case or a demo at a time ([The browser](docs/UI.md)); `sdmc:/amberlith/mode` chooses instead
([Mode file](docs/ModeFile.md)): `quick all` runs every family that needs nobody, all but pad, nvn, demo, music and pace. Naming a family
runs that family alone. nvn's window case runs only in a quick run from the mode file, never in one begun on the start
screen, `noprogress` or not. The report goes to `sdmc:/amberlith/runs/<build>/report.jsonl`
([Report](docs/Report.md)).

## Build

With devkitPro in `/opt/devkitpro`:

```sh
export DEVKITPRO=/opt/devkitpro
make                                  # amberlith.nro
make -f host.mk host-run              # the judge and the tools' tests, on this machine
gradle -p android assembleDebug       # the APK, with ANDROID_HOME and a JDK 17 or newer
make -f vita.mk                       # the VPK, with VITASDK set (docs/Vita.md)
make -f 3ds.mk                        # the 3DSX, with DEVKITPRO set and devkitARM in it (docs/3DS.md)
make -f nds.mk                        # the NDS, the same way (docs/DS.md)
make -f gba.mk                        # the GBA ROM, the same way (docs/GBA.md)
make -f ps4.mk                        # the eboot.bin, with OO_PS4_TOOLCHAIN set (docs/PS4.md)
make -f ps3.mk                        # the SELF and its package, with PS3DEV set (docs/PS3.md)
make -f ps2.mk                        # the ELF, with PS2DEV and PS2SDK set (docs/PS2.md)
make -f ps1.mk PS1_TOOLCHAIN=...      # the EXE, with a mipsel toolchain (docs/PS1.md)
make -f gc.mk                         # the DOL, with DEVKITPRO set and devkitPPC in it (docs/GameCube.md)
make -f linux.mk                      # the Linux x86-64 program, with zig on the PATH (docs/Linux.md)
make -f ounce.mk                      # the Switch 2 ExeFS, with DEVKITPRO set (docs/Ounce.md)
make -f mod.mk                        # the mod a game loads, the same way (docs/Mod.md)
make run EMULATOR=/path/to/emulator   # a quick run, started again after a crash
```

See [Build](docs/Build.md), [Running it under an emulator](docs/Emulator.md),
[Running it on Android](docs/Android.md), [On a Linux desktop](docs/Linux.md) and [Frontends](docs/Frontends.md). Every document: [docs](docs/README.md).

## Credits

Amberlith follows switch-examples and builds on libnx and deko3d; what comes from each, and from the other
projects it uses, is in [Credits](docs/Credits.md). Wimsy, ScarletNX's mascot, was drawn by Liz.

## Licence

GPL-3.0-or-later; the full text is in `LICENSE`.
