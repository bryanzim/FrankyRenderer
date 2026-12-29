# Building FrankyRenderer

Requirements: Windows x64, Visual Studio 2022 or later with Desktop development with C++, a Windows SDK containing `fxc.exe`, and **CPython 3.15 x64 or later**.

From the repository root, in a Visual Studio x64 developer shell:

```powershell
python -m pip install -r requirements.txt
python src/Tools/fetch_dependencies.py
python src/Tools/prepare_sdk.py
python src/Tools/prepare_dv_dependencies.py --ffmpeg <pinned-FFmpeg-checkout> --runtime <matching-FFmpeg-runtime-folder>
.\build.cmd
python src/Tools/package_release.py --output releases/local-packages
```

The MinGW compiler and its own zlib runtime are restored from official MSYS2 packages using the checked-in SHA256 lock file. The renderer copies of zlib, Little CMS, xxHash, Vulkan, SPIRV-Cross, shaderc and libdovi are built from the tagged GitHub sources in `src/deps/runtime-sources.lock.json`. libdovi needs Rust 1.88 or later plus `cargo-c`. libplacebo is built from our fork commit `82a60c4fe179f6caccea57c77f7ba137479dfd28`, with hash-verified local compiler packages and Python build tools. The first dependency restore also compiles those libraries; later restores reuse the verified build cache. Build from a path without spaces, or with Windows 8.3 filenames enabled. The scripts locate Visual Studio through `vswhere`; no personal SDK paths are required. Build output is `src/build/bin/FrankyRenderer.ax`. `package_release.py` creates one ZIP for both MPC-BE and PotPlayer with native FrankyRenderer support, without installing or publishing it.

The FFmpeg inputs for integrated DV processing are an additional prerequisite. Their exact source commit is pinned in `src/deps/dv-ffmpeg.lock.json` to our FFmpeg fork; the setup step verifies that revision and generates matching MSVC import libraries. See [DV build requirements](../src/DolbyVision/BUILD.md).

All build sources are under `src`, including the required compatibility interfaces and DirectShow BaseClasses in `src/DirectShow`. FrankyRenderer uses its own libplacebo/D3D11 rendering path.

## CMake

CMake 3.25 or later can build the same renderer and tests with Visual Studio 2026. The presets cover MSVC and ClangCL, x64 and Win32:

```powershell
cmake --preset msvc-x64
cmake --build --preset msvc-x64
ctest --preset msvc-x64
```

Replace `msvc-x64` with `msvc-x86`, `clang-x64`, or `clang-x86`. Each preset writes to `build/cmake/<preset>/bin/Release`. Restore the architecture's libraries before configuring: x64 uses `src/deps/msys/ucrt64` and `src/deps/lavffmpeg`; Win32 uses `src/deps/msys/mingw32` and `src/deps/lavffmpeg-win32`. Restore Win32 libraries with `python src/Tools/fetch_win32_dependencies.py` from a Visual Studio tools prompt. That restore rebuilds the tagged runtime libraries and Win32 libplacebo when the source changes, including the 16-byte heap alignment Win32 needs. `.\build.cmd` remains the scripted x64 MSVC product build.

CTest runs the native tests through `src/Tests/ctest_driver.py`, which gives each check disposable settings. File playback, renderer comparison, black-bar film tests, the interactive Direct2D UI demo, and paused-seek without `-DFRANKY_TEST_VIDEO=` are built and left for their existing harnesses. Win32 CTest uses the same driver; paused-seek stays unrun there because the restored LAV Filters are x64.

## Installers

Inno Setup 7 builds one installer per compiler from the CMake outputs. Each installer contains the x64 renderer and, when the matching Win32 tree is present, the 32-bit renderer:

```powershell
cmake --build --preset msvc-x64
cmake --build --preset msvc-x86
cmake --build --preset clang-x64
cmake --build --preset clang-x86
python src/Tools/build_installers.py
```

The setup files are written to `dist/installers`. Pass `--compiler msvc` or `--compiler clang` to build one of them. The installers register the filter; they do not replace the ZIP produced by `package_release.py`.

