# PS5Launcher • experimental Switch build
 
Version 1.0.6 bounds artwork memory at HOME startup and keeps the 1.0.4 applet resource fix. Read TROCA-SEGURA.txt before changing any HOME files.

Based on [nusaibotacc7-design/PS5-SWITCH-LAUNCHER](https://github.com/nusaibotacc7-design/PS5-SWITCH-LAUNCHER/tree/736b3b13c7ab03d87288e2de657f267563478182). Original authors retain their rights. Confirm distribution permission before publishing.

The NRO is optional for direct installation. The optional HOME override is experimental. See LEIA-ME.txt for recovery. No hardware validation yet.

## Build and check

Use the devkitPro devkita64 environment with libnx, SDL2, SDL2_image, SDL2_ttf, SDL2_mixer and libcurl. Run in a clean checkout.

```sh
make clean
make -j2
python3 tools/check_nro.py PS5Launcher.nro
python3 tests/resources.py PS5Launcher.nro
python3 tools/package.py
```

Run the installer tests on Linux with a native C++17 compiler.

```sh
g++ -std=c++17 -Wall -Wextra tests/home.cpp -o /tmp/test-ps5launcher
/tmp/test-ps5launcher
```

The NRO contains the NSO and NPDM in a PFS0 container in RomFS. Do not install that container via a game installer. The HOME code stages a new directory, verifies each file, then renames it. It refuses an existing destination. Use the same NRO to deactivate, or follow the offline recovery guide.

## Scope

- Applet type and memory pool, service and SVC permissions, isolated ExeFS staging.
- HOME key and general channel handling, foreground handoff, no automatic reboot on installation.
- Startup diagnostics after SD mount, audio and renderer fallback, thread setup checks, JSON depth guard.
- Discord is disabled for this test because the upstream implementation stores a session token on SD. Other network functionality such as artwork remains available.
- The app still needs on-device testing of boot, game selection, account handling, sleep, resume and recovery. Full stock HOME feature parity is not expected.

References for interoperability: [libnx](https://github.com/switchbrew/libnx), [Atmosphère loader](https://github.com/Atmosphere-NX/Atmosphere/tree/master/stratosphere/loader), [system message IDs](https://github.com/XorTroll/uLaunch/blob/master/libs/uCommon/include/ul/system/system_Message.hpp).

The HOME executable uses a separate adaptive heap configuration. Its bootstrap
starts a bounded trace worker after SM and FS initialization. Raw SD logging
runs independently from the normal mount, which now follows AM and time.
ARM64 entry, heap, SM, and FS failures can still precede all logging.
The optional HOME folder is outside SDCard and contains the exact three files
embedded in the NRO. Never replace or merge an existing title directory.


## Why 1.0.3 could fail before the first log

The applet NPDM specified a 16 MiB dedicated system resource. On NX, the
[applet reservation is 4 MiB](https://github.com/Atmosphere-NX/Atmosphere/blob/5a18bc2f00f87a53d229c65d8060e29eeff40b17/libraries/libmesosphere/include/mesosphere/board/nintendo/nx/kern_k_system_control.hpp#L25).
The [kernel rejects requests above it and checks exclusive use](https://github.com/Atmosphere-NX/Atmosphere/blob/5a18bc2f00f87a53d229c65d8060e29eeff40b17/libraries/libmesosphere/source/board/nintendo/nx/kern_k_system_control.cpp#L240-L257).
With zero dedicated pages the [process uses the default resource](https://github.com/Atmosphere-NX/Atmosphere/blob/5a18bc2f00f87a53d229c65d8060e29eeff40b17/libraries/libmesosphere/source/kern_k_process.cpp#L347-L372).
Keep the applet memory pool and type. The NPDM reservation is independent of the libnx heap.
In the 1.0.4 hardware test HOME reached the renderer and content scans, then stopped between "Audio and workers" and "Input". Five reports for am (2128-0100) give no qlaunch stack. These observations narrow the interval but cannot identify a single failing call.

## 1.0.5 test

HOME opens without SDL audio or the mixer. To opt in for this session only, use Configurações > Tela e Som > Ativar áudio nesta sessão. Disabled music skips all background track loading. NRO retains automatic audio initialization. Artwork workers start on separate frames after the first UI present. HOME uses libnx threads with checked return values, NRO uses SDL threads. Missing artwork workers leave the fallback UI available. On hardware the profile screen opened. Two matching HOME reports stopped at SDL_RenderPresent in nouveau after both image workers reported libnx OutOfMemory (0x559). The reports do not prove that this caused the driver fault.

## 1.0.6 test

HOME scans metadata first. After the first menu frame, it loads one nearby cover per frame, keeping at most one grid page plus two fading backgrounds during normal navigation. It retains up to four wallpapers and six logos. Low heap headroom pauses automatic artwork. The newlib heap is 128 to 192 MiB, growing above the old size only when at least 96 MiB would remain at allocation time. NRO uses its original heap and eager scan. Check home-106.log for the heap estimate at scan, first menu and frame 120. Test on hardware before release. Cover decoding can still stall on slow storage or large source images.

Run the host test with `c++ -std=c++17 tests/covers.cpp -o /tmp/covers && /tmp/covers`.
