# Tony Hawk's Pro Skater 3, recompiled for Linux and Android

An unofficial native port of the Xbox version of Tony Hawk's Pro Skater 3 (Europe disc, En/Fr/De), made by static recompilation: the game's machine code is translated to C and compiled for x86-64 and arm64. No emulator.

![Tokyo on Android](docs/screenshots/android-tokyo.jpg)

| Linux | Android |
|---|---|
| ![](docs/screenshots/linux-canada.jpg) | ![](docs/screenshots/android-suburbia.jpg) |
| ![](docs/screenshots/linux-cruise-ship.jpg) | ![](docs/screenshots/android-suburbia-wall.jpg) |
| ![](docs/screenshots/linux-2-players.jpg) | ![](docs/screenshots/android-foundry.jpg) |

The red bar shows only during automated tests.

## State

Works on Linux: all 13 levels and the tutorial, films, music, saving, two players on a split screen, the settings menu (F1, or Back+Start on a pad). The picture is true 16:9: the camera sees more at the sides; 4:3 is in the menu. The game, the renderer and the vertex work run on separate cores.

Works on Android: menus, free skating in the five levels tried (Foundry, Suburbia, Los Angeles, Tokyo, Cruise Ship) and touch controls.

The game itself stops at 60 fps. Averages over 10 s of skating, at render scale 1x:

| Device | fps |
|---|---|
| PC with an Intel Pentium N6000 | 57-60 in most levels, 50-55 in the career's opening flights, two players usually 45-50 |
| Redmi Note 11 Pro (Helio G96, Mali-G57) | Suburbia 52-60, Foundry 50-58, Los Angeles 55-58, Tokyo 44-52 |
| Xiaomi 2510ERA8BG (Snapdragon SM7635, Adreno 810) | starts; not measured |

Not checked: a whole career, the park editor, creating a skater, other editions of the disc, two players on Android. System Link is greyed out.

## Install on Android

1. Install the APK from Releases (Android 13 or newer, arm64, Vulkan 1.1).
2. Unpack the disc image of **your own** copy into a folder named `game_files` (`default.xbe` directly inside).
3. **Start the app once first**, so that it makes its own folder, then copy the files (3.3 GB):
   `adb push game_files /sdcard/Android/data/local.thps3/files/`

No game data is in this repository or in the APK. Saves are in `saves/` beside `game_files`.

Touch: a d-pad with diagonals, A B X Y, LT, RT, pause and the settings menu. White, Black, Back and the sticks need a pad.

## Build

You need your own disc in `game_files/`, Python with `capstone`, CMake and Ninja.

1. `./regen.sh --disasm` translates `default.xbe` to C in `src/recomp/gen/`, which is not in the repository.
2. Linux: put SDL2, Vulkan and glslang (static) in `deps/{include,lib}`, then
   `cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release && ninja -C build/linux thps3`, and run `./build/bin/thps3` from this folder.
3. Android: SDL2 and glslang come from Takedawn's `tools/android/fetch-deps.sh`; then `android/build-apk.sh`.

`THPS3_PGO=gen` builds a version that records a profile, `use` (the default) compiles after one. The Android profile is `pgo/android.profdata`; the one for GCC belongs to one machine's folders, so make your own.

`run-test.sh` (Linux) plays on a copy of the saves; `android/bench.sh` starts any level on the phone and measures it, with saves of its own.

## What the game needed

- The world is drawn with the fixed-function vertex unit, lights included: it runs as a program for the GPU (`xboxrecomp/src/kernel/nv2a_ff_program.c`).
- The old D3D (XDK 4039) swaps buffers with the interval in its device structure. Without it the game ran faster than 60 fps.
- File reads that stay pending, or the music stops after the first block.
- The window clip rectangle, or one half of the split screen covers the other.
- A cache of 1024 textures instead of 256: Suburbia, Los Angeles and Tokyo uploaded them again every frame.
- 16:9: the game knows 4:3 only, so the camera's view window is widened (`src/recomp_manual.c`).
- Functions the analysis does not find (`config/seed_functions.json`).

## Thanks to

This port exists because of:

- **[xboxrecomp](https://github.com/sp00nznet/xboxrecomp)** by sp00nznet and its [contributors](xboxrecomp/CONTRIBUTORS.md): the Xbox recompiler and runtime.
- **[Takedawn](https://github.com/xenophobentx/takedawn)** by xenophobentx and contributors: the Burnout 3 port that showed the way, and [its fork of xboxrecomp](https://github.com/xenophobentx/xboxrecomp) with the Vulkan renderer, settings menu, touch controls and Android support used here.
- **[xemu](https://github.com/xemu-project/xemu)**: the sound processor and GPU register code.
- **SDL2, glslang, Dear ImGui**: window, input, shaders and the menu.
- **Neversoft and Activision**: the game.

Written with AI assistance (Claude).

## Licence

MIT, as xboxrecomp ([LICENSE](LICENSE)); the parts from xemu are LGPL-2.1-or-later ([NOTICE](NOTICE)). Not affiliated with or endorsed by Activision, Neversoft or Microsoft. Tony Hawk's Pro Skater is a trademark of Activision.
