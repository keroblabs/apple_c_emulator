# Apple IIe emulator on Linux

The Linux build uses CMake 3.16+, a C11 compiler, and SDL2 development headers
(`libsdl2-dev` on Debian and Ubuntu). It does not need the external Tima OS
tree referenced by the legacy [makefile](make/makefile).

```sh
cmake -S . -B build
cmake --build build --parallel
./build/apple_emulator
```

CMake stages the supplied ROM and firmware sources in `build/images`. The
emulator uses that directory regardless of the current working directory.
Use `--images DIRECTORY` to use a different writable directory with the
same layout. It must contain `rom/APPLE2E.ROM` (32 KiB) and the `fw` sources.
Generated peripheral ROMs go under `rom/`, and printer output under `printer/`.
No boot disks are included. The default drives look for:

| Drive | Path relative to the images directory |
|---|---|
| Floppy 1 | `disks/prodos.dsk` |
| Floppy 2 | `inbox/GeoCalc v2.1 disk 1B.dsk` |
| Hard disk 1 | `hdd/hdd_01.bin` |
| Hard disk 2 | `hdd/hdd_geos.bin` |

Disk II writes are supported on writable 140 KiB sector images (35 tracks,
16 sectors per track). The emulator updates only complete, checksum-valid
sectors and replaces the image file atomically. Use a copy of important
images and do not open the same image for writing in multiple programs.
Raw bitstream formats and copy-protection layouts are not supported.

Close the SDL window to exit. Left and right Alt are the Open Apple and
Closed Apple buttons. The mouse drives the paddles and, when enabled by
guest software, the mouse card. The existing Super-key shortcuts are
Super+R (reset), Super+T (turbo), Super+Z (zoom), Super+B (benchmark), and
Super+Q (quit). Some desktop environments intercept Super-key shortcuts.

The legacy debugger and socket DMA listeners are off by default. `--network`
enables them on `127.0.0.1` at ports 2555 and 15500, respectively. They are
unauthenticated and should only be used by trusted local clients.
See the [TCP debugger guide](docs/telnet_debug.md) for commands, response
formats, and scripting examples.

## Platform and timing

The [platform interface](core/source/emulator_platform.h) gives the emulator
an SDL-independent framebuffer and input API. Its [Linux adapter](platform/sdl/emulator_platform.c)
uses the provided [SDL2 wrapper](sdl_library/README.md) for events, presentation,
and window lifetime.

The CPU, video scan, device LEDs, debugger, and socket DMA use monotonic
deadlines from [system_timer.h](system/system_timer.h). The old
[timer.c](system/timer.c)/[timer.h](system/timer.h) implementation is deprecated
and is not linked into the emulator.

Run the regression tests (including the headless SDL smoke test for boot text,
input, and HIRES rendering) with:

```sh
(cd build && ctest --output-on-failure)
```
