# SuperCan Linux

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/X4J02COYWB)

A native Linux reconstruction of the Turkish game **SuperCan**, reverse-engineered from the original Windows release (3D GameStudio A8 engine). It reads your own original game files as data; no Windows code is run and Wine is not used.

**Status: early, not playable.** The native host decodes all original resource archives, loads the original worlds and models, builds the 820 compiled script objects and runs the original compiled `main`/`_startup` code through the first frame. It then stops at the first engine routine that is not ported yet with an explicit error naming its address. Gameplay, the full renderer, the launcher and the updater are not done yet. See [Progress](docs/PROGRESS.md) and [Known issues](docs/KNOWN_ISSUES.md).

## You need the original game

No game data is included: no executables, archives, models, textures or sounds. You must own SuperCan and supply its files yourself, either an installed Windows copy or the original Inno Setup installer. SuperCan and its media belong to their respective owners. This project is not affiliated with or endorsed by them.

## Contents

| Program | Purpose |
| --- | --- |
| `supercan-assets` | Inventories and verifies an original distribution and imports its game assets (installed copy, or the setup executable via `innoextract`). |
| `supercan` | Native engine host: startup, compiled script VM, level load and first frame. |
| `supercan-scene` | SDL3/OpenGL inspector for original worlds and models. |
| `supercan-audio` | Decodes original WAVE/Ogg Vorbis sounds. |

## Building

Requirements: CMake 3.20+, a C++20 compiler, SDL3 3.4+, OpenGL, OpenSSL, libogg, FreeType, Fontconfig, Capstone 5 and Python 3 (tests). `innoextract` is needed only to import from the setup executable.

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j
ctest --test-dir build-release
```

Many tests read imported original assets and fail without them.

## Usage

```sh
# Import from an installed copy, checked against the known-build manifest
supercan-assets import /path/to/SuperCan/Game /path/to/imported docs/manifests/game-preinstalled.sha256

# Or from the original installer
supercan-assets import supercan_setup.exe /path/to/imported docs/manifests/game-preinstalled.sha256 --extractor /usr/bin/innoextract

# Inspect a world
supercan-scene --assets /path/to/imported --scene menu
```

The destination must not exist yet. Run `supercan-assets` without arguments for all commands. The `supercan` host runs against the directory it is started from, like the original `supercan.exe`; link it into the original `Game` directory and start it there.

## Documentation

- [Engine architecture](docs/ENGINE_ARCHITECTURE.md)
- [Asset formats](docs/ASSET_FORMATS.md)
- [Reverse engineering notes](docs/REVERSE_ENGINEERING.md)
- [Function map](docs/FUNCTION_MAP.md)

## License

Source-available; see [LICENSE](LICENSE) and [CONTRIBUTING.md](CONTRIBUTING.md). The bundled modified libvorbis decoder in `src/audio/vendor/original_numeric_vorbis` keeps its BSD-style license.
