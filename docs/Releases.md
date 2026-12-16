# Releases

Every push to `main` that builds becomes a nightly, and every version tag a release, each with these files and a
`.sha256` beside each, named after the version, the commit's `VERSION`, which the report's first line names too. A
nightly's carry the commit after it, `amberlith-0.18.0-0123abc.nro`. Only the CI uploads them.

| File, in version 0.18.0 | What it is |
|---|---|
| `amberlith-0.18.0.nro` | the probe, for a console's homebrew menu and an emulator |
| `amberlith-0.18.0.apk` | the probe on Android ([On Android](Android.md)) |
| `amberlith-0.18.0.vpk` | the probe on a Vita, in Vita3K and in ScarletNX's Vita runtime ([On the Vita](Vita.md)) |
| `amberlith-0.18.0.3dsx` | the probe on a 3DS, from the Homebrew Launcher, and in a 3DS emulator ([On the 3DS](3DS.md)) |
| `amberlith-0.18.0.nds` | the probe on a DS, from a card's menu, and in a DS emulator ([On the DS](DS.md)) |
| `amberlith-0.18.0.gba` | the probe on a GBA, from a flash cartridge, and in mGBA, which logs its report ([On the GBA](GBA.md)) |
| `amberlith-0.18.0.self` | the probe on a PS3 with custom firmware, sent with ps3load, and in a PS3 emulator such as xspe ([On the PS3](PS3.md)) |
| `amberlith-0.18.0.pkg` | the same program as a package, which installs it on the PS3's home menu as `AMBR00001` ([On the PS3](PS3.md)) |
| `amberlith-ps3-0.18.0.iso` | the SELF on a disc image, `PS3_GAME/USRDIR/EBOOT.BIN` beside a disc game's `PARAM.SFO`, which a PS3 emulator such as xspe boots ([Its disc](PS3.md#its-disc)) |
| `amberlith-ps2-0.18.0.elf` | the probe on a PS2 from a launcher such as uLaunchELF, and in a PS2 emulator such as xspe, which prints its report ([On the PS2](PS2.md)) |
| `amberlith-ps2-0.18.0.iso` | the ELF on a disc image whose `SYSTEM.CNF` boots it, which a PS2 emulator such as xspe boots ([Its disc](PS2.md#its-disc)) |
| `amberlith-ps1-0.18.0.exe` | the probe on a PS1 sent through a serial cable or from a disc, and in a PS1 emulator such as xspe, which prints its report ([On the PS1](PS1.md)) |
| `amberlith-ps1-disc-0.18.0.zip` | the EXE on a disc, `amberlith.cue` and the `amberlith.bin` it names, whose `SYSTEM.CNF` boots it in a PS1 emulator such as xspe ([Its disc](PS1.md#its-disc)) |
| `amberlith-ps4-0.18.0.bin` | the probe's `eboot.bin` on a PS4 with homebrew enabled from a loader that starts one, and in a PS4 emulator such as xspe ([On the PS4](PS4.md)) |
| `amberlith-linux-x86_64-0.18.0` | the probe as an x86-64 program for a Linux desktop with glibc 2.31 or later, a Steam Deck in Desktop Mode among them, run from a terminal once made executable ([On a Linux desktop](Linux.md)) |
| `amberlith-gc-0.18.0.dol` | the probe on a GameCube from a loader such as Swiss, and in a GameCube emulator such as xspe, which prints its report ([On the GameCube](GameCube.md)) |
| `amberlith-ounce-0.18.0.zip` | the probe as a Switch 2 program, which ScarletNX runs ([Ounce](Ounce.md)) |
| `amberlith-mod-0.18.0.zip` | the probe as a mod of a game, the nvn suite on the game's own driver ([Mod](Mod.md)) |

The Switch 2 program's and the mod's zips each hold an ExeFS folder, `exefs/` and its files, which goes whole where
its program is read from; the PS1's disc zip holds its CUE and its BIN, which go together, the CUE naming the BIN.

| What | Where |
|---|---|
| The newest version | https://github.com/scarletnx/amberlith/releases/latest |
| One version | `https://github.com/scarletnx/amberlith/releases/tag/v<version>` |
| The newest nightly | https://github.com/scarletnx/amberlith/releases/tag/nightly |
| One nightly (the newest 30 are kept) | `https://github.com/scarletnx/amberlith/releases/tag/nightly-<date>-<commit>` |

A file's own link is `.../releases/download/<tag>/<name>`, `.../download/v0.18.0/amberlith-0.18.0.nro`. The newest
version's NRO and its checksum without knowing its number, with GitHub's CLI (`gh release download nightly ...` takes
the newest nightly's):

```sh
gh release download -R scarletnx/amberlith -p 'amberlith-*.nro' -p 'amberlith-*.nro.sha256'
sha256sum -c amberlith-*.nro.sha256
```

`nightly`'s files are replaced one after the other, so a check that fails while a nightly lands passes when they are
fetched again; a dated nightly and a version never change. A pull request's builds are its Build run's artifacts,
named as a nightly's, `amberlith-<version>-<commit>.nro`, `.apk`, `.vpk`, `.3dsx`, `.nds`, `.gba`, `.self`, `.pkg`,
`amberlith-ps3-<version>-<commit>.iso`, `amberlith-ps2-<version>-<commit>.elf` and `.iso`,
`amberlith-ps1-<version>-<commit>.exe`, `amberlith-ps1-disc-<version>-<commit>.zip`, `amberlith-gc-<version>-<commit>.dol`, `amberlith-ps4-<version>-<commit>.bin`, `amberlith-linux-x86_64-<version>-<commit>`,
`amberlith-ounce-<version>-<commit>.zip` and
`amberlith-mod-<version>-<commit>.zip`, linked from a comment on the pull request (a fork's on the run's page).

## The CI

- **`build.yml`**, on each push to `main`, each `v*` tag and each pull request: the NRO in devkitPro's container,
  pinned by tag and digest, checked to name its own commit, clean, and uploaded as the run's artifact, and in the same
  job the Switch 2 program and the mod, each checked to name the NRO's build and uploaded as its ExeFS folder
  zipped; the APK with the runner's Gradle, JDK 21 and Android SDK, its native library checked to name the same
  commit, and uploaded the same way; the VPK with VitaSDK's build of 2026-10-15, held to its hash, its program checked
  to name the same commit, and uploaded the same way ([On the Vita](Vita.md)); the 3DSX in devkitPro's devkitARM
  container, pinned by tag and digest, its program checked to name the same commit, and uploaded the same way
  ([On the 3DS](3DS.md)); the NDS in the same container, its link held to the ARM9's 3.5 MiB, its program checked
  to name the same commit, and uploaded the same way ([On the DS](DS.md)); the GBA ROM in the same container, its
  link held to leave the heap and the stack 16 KiB each, its program checked to name the same commit, and uploaded the
  same way ([On the GBA](GBA.md)); the PS3's SELF and package with ps3dev's release of 2026-11-16, held to its hash,
  the program checked to name the same commit, the SELF and the package each by its magic, and each uploaded the same
  way, then its disc image with the runner's xorriso, read back by `tools/disc-check.py` ([On the PS3](PS3.md)); the
  PS2's ELF with ps2dev's release v2.0.0, held to its hash, checked to be a MIPS ELF that names the same commit, and
  uploaded the same way, then its disc image the same way ([On the PS2](PS2.md)); the PS1's EXE with the toolchain
  `tools/ps1-toolchain.sh` builds, kept between runs while the script stays the same, checked to name the same commit
  and to be the very file PSn00bSDK's `elf2x` makes of the ELF, and uploaded the same way, then its disc with the
  mkpsxiso `tools/mkpsxiso.sh` builds, kept the same way, read back by `tools/disc-check.py` and zipped
  ([On the PS1](PS1.md)); the GameCube's DOL in devkitPro's devkitPPC container, pinned by tag and digest, checked
  to name the same commit and to start its first section at 0x100, as elf2dol lays a DOL out, and uploaded the same
  way ([On the GameCube](GameCube.md)); the PS4's eboot with the OpenOrbis PS4 Toolchain's release v0.5.4, held
  to its hash, and the runner's clang and lld, checked to name the same commit and to start with a PS4 SELF's magic,
  and uploaded the same way ([On the PS4](PS4.md)); the Linux program with zig 0.17.1's cc, held to its hash, against
  glibc 2.31's symbols, checked to ask for none newer, to run `quick all` on the runner, to be a 64-bit ELF and to
  name the same commit, and uploaded the same way ([On a Linux desktop](Linux.md)); each disc image is the program's, the file its boot names checked to be the
  program byte for byte;
  then `make -f host.mk host-run`. Each
  artifact is named after `VERSION` and the commit, and a `VERSION` that is no version stops the build. A tag must be
  `v` and `VERSION`, or the build stops. A newer push to a pull request cancels its older build.
- **`publish.yml`**, after a Build run of a push passes: for `main`, the prerelease `nightly-<date>-<commit>` (never
  the latest) and the prerelease `nightly`, whose tag and files follow the newest, its files named as the build's
  artifacts; for a tag, its release, the latest (a tag with a `-` is a prerelease), its files named after the version
  alone. Each zip is checked to hold exactly its folder's files (`exefs/main` or
  `exefs/subsdk9`, and `exefs/main.npdm`), each starting as an NSO or an NPDM does, and the VPK to hold its
  `eboot.bin`, a SELF, and `sce_sys/param.sfo`, an SFO, the 3DSX to start with a 3DSX header, the NDS's and the
  GBA ROM's headers to name Amberlith, the PS3's SELF and package to start with a SELF's and a PKG's, the PS2's ELF
  with an ELF's, the PS1's EXE with `PS-X EXE`, the Linux program with a 64-bit little-endian ELF's, each disc image of 2048-byte sectors to have `CD001` in sector 16,
  and the PS1's disc zip to hold exactly `amberlith.cue`, naming `amberlith.bin`, and `amberlith.bin`, which starts
  with a sector's sync pattern. Each release lists the changes since the one before.
- A version's release also gets a message on Discord, on the channel of the secret `DISCORD_WEBHOOK_RELEASES`;
  without it, nothing is posted there and the run says so.

To release a version: count the cases (below), change `VERSION` on `main`, tag that commit `v<VERSION>` and push the
tag. The scripts are in
`.github/scripts`; `make -f host.mk host-run` runs their tests against a fake GitHub and a fake Discord.

## Counting the cases

Every count of cases in the docs is a block between `<!-- counts: ... -->` and `<!-- /counts -->`, written by
`tools/case-counts.py` from [the catalogue](cases.tsv), `docs/cases.tsv`: a line a case, its suite, its family, its
judge, where its expected answer comes from ([the report](Report.md)) and the builds that ran it. The CI fails when a
block is not what the catalogue gives, when `source/origin.c` has no row for a suite that judges a machine, and when
the host build ran a case the catalogue does not give it or said another source, so a judge, libc or music case added
shows at once; the cases only a machine runs are counted again before each release, on the commit to be released:

```sh
make run EMULATOR=/path/to/emulator TIMEOUT=3600 MODE="quick hooks all pad nvn demo music pace game stress level=0 level=1 level=2 level=3 level=4 level=5"
make -f host.mk host-run
python3 tools/case-counts.py catalogue nro=<that run's report.jsonl> host=amberlith-host-report.jsonl \
    ps2=<the PS2's ELF's report.jsonl, tools/ps2-report.py's from a run's tty: lines>
python3 tools/case-counts.py write
```

and commit `docs/cases.tsv` with the blocks. Those words run every family at the default frames: the game and demo
cases' names carry the number of frames, and a demo's judged frames need 600. The launch's limit is an hour: a launch
stopped at the default minute skips the case it was in, and the pace family alone takes two. Pad waits for a person,
and its cases skipped unanswered keep the judge the catalogue had for them. A build given alone updates only its own
cases (`ounce=` the Switch 2 build's report, for nvn2; `apk=` Android's); `python3 tools/case-counts.py unjudged
[FAMILY]` lists the cases with no judge, or none known yet, and `unsaid [FAMILY]` the cases with a judge whose lines
said no source.
