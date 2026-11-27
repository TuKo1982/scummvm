# ScummVM for AmigaOS 3 / Vampire V4 (ScummVM_SAGA_080)

This branch (`amigaos3-port`) is [ScummVM](https://www.scummvm.org) 2026.4.0
with a native AmigaOS 3 backend for the **Vampire V4** (68080 CPU, SAGA video,
ARNE audio). It does not use SDL: the picture goes straight to SAGA and the
sound straight to ARNE, with no RTG driver and no AHI in between.

The binary release is **ScummVM_SAGA_080** on Aminet (`game/misc`), with its
source archive `ScummVM_SAGA_080_src.lha`. Current version: **2026.4.0.2**
(ScummVM 2026.4.0, revision 2 of this port).

For ScummVM itself (games, engines, documentation), see the main
[README.md](../README.md) and [scummvm.org](https://www.scummvm.org).

## Features

- Games full screen on SAGA, 16-bit (default) or 8-bit pixels, triple,
  double or direct buffering (flips in a VBL interrupt).
- Audio on the ARNE channels without AHI; AHI when ARNE is not there.
- Launcher in a Workbench window in 65536 colours. On the V4 the window
  content is shown by the **SAGA PiP** (picture in picture), mixed by the
  hardware over the Workbench: no RTG blits. A Picasso96 window is the
  fallback. Small games are doubled in the window.
- Alt+Return switches between window and full screen.
- Ogg Vorbis audio through Tremor (integer decoder): compressed videos and
  speech made with the ScummVM tools, CD audio tracks, enhanced music packs.
- SCUMM engine 68k assembler routines (costumes, graphics).
- The RTG (Picasso96) and AHI paths also exist, for 68040/68060 machines;
  only the Vampire V4 has been tested.

## Requirements

- Vampire V4 (68080 with SAGA and ARNE), AmigaOS 3.x.
- For the launcher window: a true-colour (RTG) Workbench; otherwise the
  launcher opens full screen.
- Your own game data files.

## Settings (`scummvm.ini`, `[scummvm]` section)

| Key | Values (default first) | Meaning |
|---|---|---|
| `amiga_video` | `auto`, `saga`, `rtg` | display: SAGA on a V4, RTG otherwise |
| `amiga_saga_pixels` | `16`, `8` | SAGA pixel size for games |
| `amiga_buffering` | `triple`, `double`, `direct` | SAGA buffering |
| `amiga_audio` | `auto`, `arne`, `ahi` | audio output |
| `output_rate` | `22050` | mixing rate (Hz) |
| `audio_buffer_size` | `1024` | samples per audio block |
| `amiga_gui_window` | `true`, `false` | launcher in a window |
| `fullscreen` | `true`, `false` | games full screen |
| `amiga_window` | `pip`, `p96` | window drawn by the SAGA PiP or by Picasso96 |
| `amiga_pip_dx`, `amiga_pip_dy` | `17`, `-1` | PiP position offsets (pixels) |
| `amiga_pip_dw`, `amiga_pip_dh` | `0`, `0` | PiP size adjustments |
| `amiga_delay` | `timer`, `busy` | how short waits are done |
| `amiga_log` | `false`, `true` | log messages to the Shell |

ScummVM rewrites `scummvm.ini` when it quits: edit it only while ScummVM is
not running.

## Compressed game audio

Ogg Vorbis files made with the ScummVM tools work: `compress_scumm_san`
(videos), `compress_tinsel` (Discworld speech), `compress_scumm_sou` (Day of
the Tentacle, Sam & Max), `compress_agos` (Simon). ScummVM 2026 no longer
reads compressed `.BUN` files nor a compressed `monster.sou` of Full Throttle:
The Dig, Full Throttle and The Curse of Monkey Island need their original
`.BUN` and `MONSTER.SOU` files.

As the mixer runs at 22050 Hz, music packs recorded at 44.1 kHz can be
re-encoded to 22050 Hz: same sound, about a third less CPU for the audio.

## Building

Linux host with an m68k-amigaos cross toolchain (the release uses the
ApolloCrossDev GCC 6.5, `m68k-amigaos-gcc`, libnix):

```sh
git clone --branch amigaos3-port https://github.com/TuKo1982/scummvm.git
sh scummvm/dists/amigaos3/build-deps.sh   # Tremor, zlib, libpng -> ./prefix
mkdir build-amiga && cd build-amiga
ASFLAGS="-m68040" CXXFLAGS="-m68040 -m68881" LDFLAGS="-m68040 -m68881" \
../scummvm/configure --host=m68k-amigaos --backend=amigaos3 \
    --enable-release \
    --disable-engine=hugo,director,cine,ultima,pink,wage,pelrock \
    --with-tremor-prefix=$(pwd)/../prefix \
    --with-zlib-prefix=$(pwd)/../prefix \
    --with-png-prefix=$(pwd)/../prefix
make -j8
m68k-amigaos-strip -o ScummVM scummvm
```

The data files (`dists/engine-data`, `gui/themes`) and documents of the
binary archive come from the ScummVM 2026.4.0 release.

## Source layout

| Path | Content |
|---|---|
| `backends/platform/amigaos3/` | OSystem, startup, timers, logging |
| `backends/graphics/amigaos3/` | SAGA, RTG, SAGA PiP and Picasso96 window displays |
| `backends/mixer/amigaos3/` | ARNE and AHI audio |
| `backends/events/amigaos3/` | Intuition input |
| `backends/fs/amigaos/amigaos3-*` | dos.library files and buffered read stream |
| `dists/amigaos3/build-deps.sh` | builds Tremor, zlib and libpng |

Tags: `ScummVM_SAGA_080-2026.4.0.1`, `ScummVM_SAGA_080-2026.4.0.2`.

## Licence

ScummVM is free software under the GNU GPL version 3 or later
([COPYING](../COPYING); other licences of included parts in
[LICENSES](../LICENSES)). This port is under the same licence.
