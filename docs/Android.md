# On Android

## Index

* [The APK](#the-apk)
  * [Build it](#build-it)
  * [Run it on a device or the emulator](#run-it-on-a-device-or-the-emulator)
  * [Run it on ScarletNX's Android layer](#run-it-on-scarletnxs-android-layer)
  * [What it runs](#what-it-runs)
  * [GPU bring-up (Adreno and Mali)](#gpu-bring-up-adreno-and-mali)
* [The NRO in an emulator's Android build](#the-nro-in-an-emulators-android-build)

Two ways: Amberlith's own APK asks Android itself, and the NRO asks an emulator that runs on Android.

## The APK

`android/` is Amberlith's Android frontend ([Frontends](Frontends.md)): one APK, package `org.scarletnx.amberlith`,
whose native library holds the engine and the libc family's cases, the same C the NRO runs, beside Android's own
cases. It runs on a device or the emulator, the reference, and on ScarletNX's Android layer (`scarletnx-android`),
and both write the same report, so a case that passes on Android and fails on the layer names something the layer
does differently.

### Build it

```sh
ANDROID_HOME=~/Android/Sdk JAVA_HOME=/path/to/jdk gradle -p android assembleDebug -Pamberlith.out=/tmp/amberlith-apk
```

The SDK needs platform 36, NDK 28.2.13676358 and CMake 3.31.6; Gradle 9 on JDK 17 or newer. `-Pamberlith.out` puts
everything the build writes under that folder (without it, `android/build`); the APK is
`gradle/outputs/apk/debug/amberlith-debug.apk` there, debuggable and signed with the machine's debug key, with the
native library for `arm64-v8a` (phones, the layer) and `x86_64` (the emulator). Java and C only: no Kotlin, no C++
runtime, no library. The build names itself from `VERSION` and git as the NRO's does ([Versions](Versions.md)), so a
report's folder is the commit's.

A name the native code binds by (a class `FindClass` asks for, a function's JNI name) builds whether the Java side has
it or not, and ART refuses the library at its load or the call at run time; `tools/test_android_jni.py`, which the host
run runs, holds each one to a class and a native method of `android/src/main/java`.

### Run it on a device or the emulator

```sh
android/tools/run-adb.sh --serial SERIAL --apk amberlith-debug.apk --out DIR [--mode "quick libc" | --suite adreno | --suite mali]
android/tools/run-adb.sh --suites
```

The package must not be on the device yet: the script installs it, launches it with the words for its mode file
(`quick` when neither `--mode` nor `--suite` is given; `--suite` runs one Android suite alone and `--suites` lists
them) and `machine=android@<its Android release>` for the [ban
list](Crashes.md#the-ban-list), unless the words name a machine, watches logcat, pulls the report and the journal and
uninstalls it, also when it fails. It sends no input. A launch that ends before `AMBERLITH DONE`, goes silent, or says
the run did not start (a launch right after a boot can, before the app has its storage) is launched again, and the
engine goes on after the case it ended inside, as on the console ([When the program ends in the middle](Crashes.md)).
One it stopped for going silent (`--stall`) or running past `--timeout` is said in the run's journal on the device,
so that case is skipped as a timeout rather than a crash ([A launch stopped at its time
limit](Crashes.md#a-launch-stopped-at-its-time-limit)).

By hand: `adb shell am start -n org.scarletnx.amberlith/.ProbeActivity --es mode "quick libc"` launches it with
those words, which the app writes to its mode file first (adb's shell cannot write the app's folder before the app
has run); without the extra it reads the file as it is. The root is the app's external files,
`/storage/emulated/0/Android/data/org.scarletnx.amberlith/files/amberlith/`, with `mode` in it and the report under
`runs/` as on the console's card ([The report](Report.md)); `last-run` names the folder. Every line also goes to logcat under the tag `amberlith`, the last one
`AMBERLITH DONE` with the counts.

### Run it on ScarletNX's Android layer

```sh
android/tools/run-scarletnx.sh --driver BUILD/scarletnx-android --apk amberlith-debug.apk --out DIR [--mode WORDS]
```

It runs the driver headless with an empty home of the run's own in `DIR/home`, the mode file in the app's place there,
with `machine=scarletnx-android` beside the words unless they name a machine, launches it again after a crash as
`run-adb.sh` does, and copies the report out. `--java-home` and `--framework` go to the driver.

### What it runs

The judge first, as everywhere; then, in a run whose mode file names no family, every family Android has, since
none needs a person, a server or sound:

| family | suites | what they ask |
|---|---|---|
| `libc` | libc, system, socket ([libc](families/Libc.md)); bionic | the C library as every frontend has it; then bionic's own words for what the standard leaves open, the loader, `mmap`, `/proc/self`, signals, properties |
| `graphics` | gles, adreno, mali | EGL, and GLES 1.1, 2 and 3 drawing read back by pixels; a surface and a context destroyed while another thread has them; Adreno GPU bring-up probes (KGSL identity, Vulkan capabilities, AHB gralloc/UBWC layout, Vulkan UBWC planes, KGSL ioctl latencies) and Mali GPU bring-up probes (sysfs identity, `/dev/mali0` kbase CSF/JM properties, Vulkan capabilities + DRM format modifiers, AHB gralloc/AFBC layout) |
| `net` | net | Java sockets on loopback, and names that never resolve, in Java and through bionic's resolver |
| `jni` | jni | `JNI_OnLoad`, both bindings, `FindClass` from two kinds of thread, strings, exceptions, arrays, calls; what threads that ran native code leave when they end |
| `framework` | framework, resources | the framework's Java API an app calls, and its resources: strings, plurals, typed values, binary XML, a layout, assets |
| `pace` | soccost | only when named or in the cost mode (`costonly`, `costboth`): the cost probes a Linux desktop shares (`source/soccost.c`), with Android's own between them (`soccost_android.c`: KGSL, FastRPC, NNAPI, the display's rate and AAudio's bursts), and their export into the run's folder, as on a desktop ([The cost probes](Linux.md#the-cost-probes-and-what-they-export)); the CPU's props on xspe's `a64` |

The Java cases report through the engine: each says it starts before its work and how it ended after, so a case
that ends the process is the one the next launch skips. Headless/automated launches (`--es mode ...` or
`run-scarletnx.sh`) exit automatically when the report closes; opening the app from the Android launcher shows an
interactive GPU Probe UI with one-tap **Run GPU Probe** (fast Adreno + Mali run without the CPU reference suites),
**Run Full Quick**, **Copy Summary**, and **Share / Save Report** (`report.jsonl` via `ContentProvider` and
Downloads).

### GPU bring-up (Adreno and Mali)

The `adreno` and `mali` suites under `graphics` collect the on-device facts needed to bring up Qualcomm Adreno and
ARM Mali GPUs without root or manual C compilation:
- `adreno`: Android/sysfs identity and `/dev/kgsl-3d0` properties (`chip_id`, `gpu_id`, `gmem_size`, `ubwc_mode`,
  `highest_bank_bit`, `uche_gmem_vaddr`), dynamic `libvulkan.so` physical device capabilities, `AHardwareBuffer`
  gralloc scanout and UBWC layout checks against `ubwc.lisp`, Vulkan AHB import with raw dma-buf UBWC plane counts,
  and KGSL submit/fence/wait latency measurements.
- `mali`: Android/SoC and `/sys/class/misc/mali0/device` sysfs identity, `/dev/mali0` kbase `VERSION_CHECK` (CSF UK
  1.x and JM UK 11.x) and `GET_GPUPROPS` (`product_id`, `kbase_product`, shader core mask, L2 slices/cache, CSF
  global interface), dynamic `libvulkan.so` physical device capabilities (vendor `0x13B5`, AHB extensions,
  `VK_EXT_image_drm_format_modifier` AFBC counts), and `AHardwareBuffer` gralloc scanout/AFBC layout probes.

On mismatched GPUs, emulators, or kernels that restrict `/dev/kgsl-3d0` or `/dev/mali0`, vendor-specific cases skip
cleanly as `unavailable` rather than failing or crashing.

```sh
android/tools/run-adb.sh --serial SERIAL --apk amberlith-debug.apk --out DIR --suite adreno
android/tools/run-adb.sh --serial SERIAL --apk amberlith-debug.apk --out DIR --suite mali
adb shell am start -n org.scarletnx.amberlith/.ProbeActivity --es mode gpu-probe
python3 tools/gpu-model-report.py DIR/report.jsonl
```

`tools/gpu-model-report.py` (and `tools/adreno-model-report.py`) reads the resulting `report.jsonl` (or a logcat
capture), auto-detects Adreno or Mali (`--vendor auto|adreno|mali`), and prints a summary plus a starter
`(defmodel ...)` skeleton for `xspe` (`--format lisp` for Lisp alone, `--format json` for structured JSON).

## The NRO in an emulator's Android build

The same NRO runs in an emulator's Android build, and the report is under the app's own SD card. For Eden (package
`dev.eden.eden_emulator`; other build types add a suffix, which `adb shell pm list packages | grep eden` shows):

```sh
adb install -r Eden.apk && adb push amberlith.nro /sdcard/amberlith.nro && \
adb shell 'd=/sdcard/Android/data/dev.eden.eden_emulator/files/sdmc/amberlith; mkdir -p $d && rm -f $d/runs/*/report.jsonl && echo "quick label=phone" > $d/mode'
# open /sdcard/amberlith.nro from the app, wait for it to leave by itself, then:
d=/sdcard/Android/data/dev.eden.eden_emulator/files/sdmc/amberlith
adb pull "$d/$(adb shell cat $d/last-run | tr -d '\r')/report.jsonl" report-android.jsonl
```

Deleting the reports makes the next launch start a run instead of going on with one. Two builds of one package
share the folder: a label per emulator build (`label=eden-nightly`) keeps their reports apart. When the app stops in
the middle of a run, open the program again and it goes on ([When the program ends in the middle](Crashes.md)); the
report is whole once it ends on its summary. Write down the phone and the driver beside the file: the report has
them only as far as the emulator logs them.
