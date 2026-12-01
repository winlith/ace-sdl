# ace-sdl

A reimplementation of the engine behind the 1996 Windows 3.1 game *Ace Ventura*, written in
C++17 on SDL2. It runs the original game's data files on modern Linux and Windows.

![ace-sdl running the original game](media/screenshot.png)

**No game data is included.** You need your own copy of the original game; ace-sdl reads its
files (`ACE.BIN`, the other `.bin` scene files and the rest of the installed game directory).

## Supported releases

- The original English release is supported (its engine DLLs have names ending in `02`).
- Releases built on the newer engine (engine DLL names ending in `03`) are not supported yet;
  ace says so when it is started on one.

## Building

Requirements: CMake 3.20 or newer, a C++17 compiler, and the SDL2 libraries:

- SDL2
- SDL2_ttf 2.20 or newer
- SDL2_mixer 2.6 or newer, with FluidSynth support for MIDI music (without it the game runs
  with silent music)

### Linux

Install the development packages of SDL2, SDL2_ttf and SDL2_mixer from your distribution, then:

```sh
cmake -S . -B build
cmake --build build
```

### Windows

Build with Visual Studio 2022 (MSVC) and get the libraries from [vcpkg](https://vcpkg.io)
(`sdl2`, `sdl2-ttf`, `sdl2-mixer` with the `fluidsynth` feature, triplet `x64-windows`), then
configure with vcpkg's toolchain file:

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=<vcpkg root>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config RelWithDebInfo
```

## Running

Copy the built executable and the `assets` directory next to it into the directory of the
installed game (the one containing `ACE.BIN`) and run it from there. On Windows, also copy the
DLLs the build placed next to `ace.exe` (SDL2 and its libraries).

Alternatively, leave them where they are and point the executable at the game:

```
ace --data DIR
```

`DIR` is the directory of the installed game. Either way, the `assets` directory must stay next
to the executable. Saved games and settings (`7thlevel.ini`) are written to the game directory.

Keys of the port itself: F10 toggles smooth scaling, F11 toggles fullscreen.

## Legal

This project is not affiliated with or endorsed by the owners of the original game.
"Ace Ventura" is a trademark of its respective owner and is used here only to identify the game
whose data this engine runs. The engine contains no code or assets from the original game.

ace-sdl is released under the MIT licence (see [LICENSE](LICENSE)).

Third-party files distributed alongside it keep their own licences:

- `assets/fonts/LiberationSans-Regular.ttf`: Liberation Sans, SIL Open Font License 1.1
  (`assets/fonts/LICENSE`).
- `assets/soundfonts/TimGM6mb.sf2`: TimGM6mb General MIDI soundfont, GNU GPL version 2
  (`assets/soundfonts/README`, `assets/soundfonts/COPYING`). It is a separate work, loaded as
  data, not part of the engine.
