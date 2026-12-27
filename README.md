# NFSIISE

![Screenshot](https://raw.githubusercontent.com/zaps166/GitHubCommonContents/master/Screenshots/NFSIISE.png)

Cross-platform wrapper for Need For Speed™ II SE with OpenGL 2.0 / OpenGL ES 2.0 rendering and TCP multiplayer.

The wrapper is written in C++20 and uses SDL3; its source is located in
`src/`. The original 32-bit game code is ported to portable C++ for 32/64-bit
little-endian CPUs and regenerated from `src/asm/NFS2SE.asm` by
`src/tools/nfs_asm_to_cpp.py` during the build.

## Requirements

- CMake 3.16 or newer and Ninja (the examples below use the Ninja generator)
- A C++20 compiler (Clang/GCC on Linux; Apple Clang on macOS; MinGW-w64 on Windows)
- SDL3 3.4 development package with CMake config files
- Python 3 (used at build time to generate `src/game/NFS2SE.cpp`)
- Git submodules: `src/asm` and `src/third_party/toml++`

Initialize submodules after cloning:

```sh
git submodule update --init src/asm src/third_party/toml++
```

## Build

Build a release binary on Linux from the repository root:

```sh
cmake -S src -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release
```

The resulting Linux binary is `build/release/nfs2se`. On macOS, build natively
with Apple Clang and an SDL3 3.4 CMake package using the same commands.

For Windows, cross-compile with the MinGW-w64 toolchain:

```sh
cmake -S src -B build/windows-release -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/src/cmake/toolchains/mingw64.cmake"
cmake --build build/windows-release
```

The resulting Windows binary is `build/windows-release/nfs2se.exe`. Use
`src/cmake/toolchains/mingw32.cmake` instead of `mingw64.cmake` for a 32-bit
Windows build (in a separate build directory if needed).

For Android (API 25 / Android 7.1 or newer), install Android SDK platform 36,
build-tools 35.0.0, NDK 27.3.13750724 and SDK CMake 3.31.6. Copy the SDL3 3.4
`.aar` from the SDL3 3.4 Android archive into `src/Android/app/libs/`, set
`ANDROID_HOME` and `JAVA_HOME` (JDK 17+), then build with Gradle:

```sh
cd src/Android
./gradlew assembleRelease
```

The installable APK is
`src/Android/app/build/outputs/apk/release/app-release.apk` (arm64-v8a and
armeabi-v7a).

## Run

Copy the `fedata` and `gamedata` directories from the Need For Speed™ II SE
CD-ROM (the game data is not included in this repository) into the
`Need For Speed II SE/` directory. This directory already contains the
required text files (`text.eng`, `text.fre`, `text.ger`, `text.ita`,
`text.spa`, `text.swe`). Run `nfs2se` (or `nfs2se.exe` on Windows) with the
current directory containing:

- `fedata/pc/`
- `gamedata/`
- `text.eng`, `text.fre`, `text.ger`, `text.ita`, `text.spa`, `text.swe`

Use the bundled `text.*` files from this repository, not the original ones
from the CD-ROM, because the bundled files have been modified for this port.

The wrapper resolves existing path components case-insensitively; if multiple
case variants match, it shows an error and exits. `open_config.bat` in
`Need For Speed II SE/` opens the Windows configuration file in Notepad.

On Android, long-press the app icon and use the **Import game data** shortcut
to select a ZIP file containing `fedata/`, `gamedata/` and `text.*`; **Toggle
widescreen** switches between 4:3 and experimental widescreen (takes effect on
the next launch).

The Android back button acts as `Escape`. Configuration and saves are stored in
the app's private storage.

## Configuration

Configuration is stored in TOML v1 and is created with defaults on first run:

- Linux/macOS: `~/.nfs2se/nfs2se.toml`
- Windows: `%APPDATA%\nfs2se\nfs2se.toml`
- Android: app private storage

The available options are described in comments in the generated TOML file.
There are no command-line or environment-variable configuration overrides.

### Video & Full HD Widescreen (`[video]`)

```toml
[video]
display_mode = 3              # 0=640x480 int, 1=640x480 linear, 2=4:3 fit, 3=Full HD widescreen (default, fills 16:9/20:9/21:9)
full_hd = true                # native Full HD target (minimum 1920x1080 on desktop, native pixels on 1440p/4K/mobile)
renderer = "auto"             # "auto" | "opengl2" | "gles2"
start_fullscreen = true       # desktop fullscreen (Alt+Enter toggles; windowed starts at Full HD 16:9)
vsync = true
```

### Graphics & Remaster Options (`[graphics]`)

```toml
[graphics]
render_mode = "enhanced"      # "classic" | "enhanced" | "remaster"
render_scale = 1.0            # 1.0 .. 2.0 internal supersampling
msaa = 4                      # 0, 2, 4 or 8 hardware MSAA (GL 3.3 / GLES 3.0)
per_pixel_lighting = true     # 3D Sobel normals, micro-detail, hemisphere lighting & clearcoat horizon reflections
ssao = true                   # real-time depth-buffer Screen-Space Ambient Occlusion
ssao_intensity = 0.55         # 0.0 .. 1.0
ssr = true                    # real-time depth-aware Screen-Space Road Reflections
ssr_intensity = 0.35          # 0.0 .. 1.0
fxaa = true                   # screen-space anti-aliasing
bloom = true                  # 3-level progressive linear HDR bloom (bright lights only)
bloom_intensity = 0.22        # 0.0 .. 1.0
sharpen = true                # contrast-adaptive sharpening (CAS)
sharpen_intensity = 0.22      # 0.0 .. 1.0
motion_blur = true            # speed-reactive radial motion blur
motion_blur_intensity = 0.28  # 0.0 .. 1.0
exposure = 0.95               # 0.5 .. 1.8 calibrated linear filmic exposure
tone_mapping = "aces"         # "none" | "aces" | "reinhard"
anisotropy = 16               # 1, 2, 4, 8 or 16
hd_textures = true            # load textures/<64-bit-hash>.png replacements
dump_textures = false         # export original textures to textures/dump/<hash>.png
```

- **`classic`**: Preserves the original single-pass OpenGL 2.0 / GLES 2.0 look.
- **`enhanced`** *(default)*: Enables the Next-Gen Full HD OpenGL 3.3 / GLES 3.0 pipeline on the real game — true native 1920×1080+ widescreen FBO (zero pillarbox bars, 1:1 square pixels up to 21:9/20:9), Hardware 4x MSAA + `RGBA16F` HDR framebuffer, texel-space adaptive texture sharpening + Sobel normal mapping, UV-locked micro-detail synthesis (asphalt grit, stone & metallic car paint depth), hemisphere sky/ground lighting + clearcoat horizon reflections, Glide-depth-calibrated SSAO contact shadows and Screen-Space Road Reflections (SSR), 3-level progressive linear HDR bloom, calibrated linear-space ACES filmic tone mapping, speed-reactive radial motion blur, CAS sharpening, 16x anisotropic filtering, and HD PNG texture packs. Menus stay razor-sharp and true-to-color.
- **`remaster`**: Activates the hybrid 3D PBR render engine (`src/remaster/`) during races — Cook-Torrance GGX + clearcoat metallic car paint, **3-Cascade Directional Shadow Maps (CSM)** with texel snapping and smooth cascade blending, **dynamic procedural skydome** (animated 2-layer drifting clouds, solar/lunar discs, atmospheric horizon scatter, and nighttime twinkling starfield), **real EA QFS/FSH textures with NFS2 `CarMaterials` alpha-channel paint masking**, **dual-cone vehicle headlight spotlights**, animated steering/spinning wheels, wet-asphalt rain reflections, and full authentic NFS II SE `.geo` / `.trk` / `.col` asset parsing — while compositing the original 2D HUD, menus, and cockpit on top.

### HD Texture Packs & Modern 3D Models (`.glb`)

- **HD Textures**: Set `dump_textures = true` once to export original RGBA textures to `textures/dump/<hash>.png`. Place upscaled or custom PNG replacements at `textures/<hash>.png` and keep `hd_textures = true`.
- **3D Model Replacements (`remaster` mode)**: Place modern glTF 2.0 binary models at `assets/cars/<car_id>.glb` or `assets/tracks/<track_id>.glb`. When absent, the renderer automatically resolves authentic Need For Speed™ II SE PC files (`gamedata/carmodel/pc/<stem>.geo` + `.qfs` and `gamedata/tracks/se/trXX.trk` + `.col` + `.qfs`) using case-insensitive lookups, EA QFS/RefPack decompression, FSH/SHPI decoding, and generated smooth normals and tangents.

## Features and status

- Native C++ port for 32/64-bit little-endian CPUs, with the Win32/Glide
  wrapper replaced by C++20 and SDL3.
- True native Full HD (`1920×1080`+) and edge-to-edge Hor+ widescreen rendering
  (`display_mode = 3` by default, up to `2.4:1` for 16:9, 16:10, 20:9 Android,
  and 21:9 ultrawide displays) with zero pillarbox bars and independent X/Y
  pixel scaling.
- Modern OpenGL 3.3 / OpenGL ES 3.0 context support with automatic fallback to
  OpenGL 2.0 / OpenGL ES 2.0, native non-power-of-two texture dimensions,
  16 MiB host texture heap, mipmapping, 16x anisotropic filtering, and negative
  mip LOD bias.
- Next-Gen per-pixel lighting & material pipeline: adaptive texel sharpening,
  Sobel normal mapping, UV-locked micro-detail, hemisphere lighting, clearcoat
  sky/horizon reflections, depth-buffer SSAO, depth-aware SSR road reflections,
  3-level linear HDR bloom, speed-reactive radial motion blur, ACES/Reinhard
  tone mapping, CAS sharpening, and internal supersampling (`render_scale`).
- Hash-based HD PNG texture replacement (`textures/<hash>.png`) and texture
  dumping (`textures/dump/<hash>.png`).
- Hybrid 3D PBR remaster engine (`render_mode = "remaster"`) with OpenNFS /
  LibOpenNFS (MIT)-inspired authentic EA NFS II SE asset loaders (QFS/RefPack
  LZ77 decompressor, FSH/SHPI texture archives, `CarMaterials` paint-channel
  masking, 140-byte PC `.geo` car geometry, `"TRAC"` `.trk` + `"COLL"` v11
  `.col` tracks & roadside structures, and `.glb` glTF 2.0 overrides),
  3-cascade CSM directional shadows with smooth cascade blending, dynamic
  procedural skydome (animated clouds, sun/moon & starfield), dual-cone
  headlight spotlights, Cook-Torrance + clearcoat car paint, animated wheels,
  and wet-asphalt rain response.
- Cockpit view.
- Night-mode cheat (hold `N` while loading a race).
- In-game "level of detail" option in Graphics Options switches between
  maximum detail and the original distance/load-based dynamic LOD mode.
  On slower hardware set it to `original` for better performance.
- Keyboard, mouse, game controller with force feedback, touch input and TCP network
  play. Serial/modem and IPX legacy paths were removed.
- Language selection for the six original game languages.

## Function keys in-game

- `F1` — toggle rain
- `F4` — toggle horizon
- `F5` — toggle HUD (player 1)
- `F6` — toggle HUD (player 2)
- `F7` — toggle mirror
- `F8` — toggle music
- `F9` — toggle sound effects
- `F10` — brightness
- `F11` — reset car (player 1)
- `F12` — reset car (player 2)

## License

The wrapper source code is covered by the repository `LICENSE` (MIT).
Generated game code and third-party components remain subject to their own
respective rights and licenses; Need For Speed™ II SE is a trademark of
Electronic Arts.
