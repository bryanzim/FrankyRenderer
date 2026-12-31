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

The MinGW compiler and its own zlib runtime are restored from official MSYS2 packages using the checked-in SHA256 lock file. The renderer copies of zlib, Little CMS, xxHash, Vulkan, SPIRV-Cross, shaderc and libdovi are built from the tagged GitHub sources in `src/deps/runtime-sources.lock.json`. libdovi needs Rust 1.88 or later plus `cargo-c`. libplacebo is built from our fork commit `112a3cffefcf5438746054a5da339db76cf3f50a`, with hash-verified local compiler packages and Python build tools. The first dependency restore also compiles those libraries; later restores reuse the verified build cache. Build from a path without spaces, or with Windows 8.3 filenames enabled. The scripts locate Visual Studio through `vswhere`; no personal SDK paths are required. Build output is `src/build/bin/FrankyRenderer.ax`. `package_release.py` creates one ZIP for both MPC-BE and PotPlayer with native FrankyRenderer support, without installing or publishing it.

The FFmpeg inputs for integrated DV processing are an additional prerequisite. Their exact source commit is pinned in `src/deps/dv-ffmpeg.lock.json` to our FFmpeg fork; the setup step verifies that revision and generates matching MSVC import libraries. See [DV build requirements](../src/DolbyVision/BUILD.md).

All build sources are under `src`, including the required compatibility interfaces and DirectShow BaseClasses in `src/DirectShow`. FrankyRenderer uses its own libplacebo/D3D11 rendering path.

## CMake

CMake 4.3 or later can build the same renderer and tests with Visual Studio 2026. The presets cover MSVC and ClangCL, x64 and Win32:

```powershell
cmake --preset msvc-x64
cmake --build --preset msvc-x64
ctest --preset msvc-x64
```

Replace `msvc-x64` with `msvc-x86`, `clang-x64`, or `clang-x86`. Each preset writes to `build/cmake/<preset>/bin/Release`. Restore the architecture's libraries before configuring: x64 uses `src/deps/msys/ucrt64` and `src/deps/lavffmpeg`; Win32 uses `src/deps/msys/mingw32` and `src/deps/lavffmpeg-win32`. Restore Win32 libraries with `python src/Tools/fetch_win32_dependencies.py` from a Visual Studio tools prompt. That restore rebuilds the tagged runtime libraries and Win32 libplacebo when the source changes, including the 16-byte heap alignment Win32 needs. Win32 FFmpeg is built with `-mstackrealign` so GCC SSE stores stay valid when MSVC or Clang-cl call in with a 4-byte-aligned stack. `.\build.cmd` remains the scripted x64 MSVC product build.

CTest runs the native tests through `src/Tests/ctest_driver.py`, which gives each check disposable settings. Each preset runs tests in parallel. GPU tests stay serial. Tests that read or write the shared shaders folder also stay apart from each other. The filter scenarios in `test_filter`, including NV12, interlacing, queues, snapshots, and the GPU flush race, are separate CTest entries. Unit tests also cover Blu-ray playlist times, Blu-ray layer PIDs, enhancement RPU NAL extraction, Profile 7 MEL picture match, backward seek, separate enhancement track, playlist clip switch, Blu-ray MPEG-TS PIDs, the source probe selecting Profile 7 from those PIDs, Profile 5, Profile 8, and HDR10+ file metadata for decoders that attach none, container mastering and light from the Matroska header, MP4 mastering and light, header mastering preferred over a later stream SEI, the connected-pin source path used during playback, MEL Prepare, Profile 7 NV12 rejection after P010, Cancel and Resume, changed upstream pictures for Profile 7, Profile 5, Profile 8, and HDR10+, 8-bit SDR then P010 selecting Profile 5, ResetTimeline keeping FileMetadata, Profile 7 preroll Prepare, interlaced MEL Prepare, NV12 PQ selecting Profile 5, rate-only changed pictures for Profile 5, Profile 7, and HDR10+, layered Profile 7 FileMetadata staying empty, Prepare mapping the segment start and playback rate, SetDevice requiring a native sample, two unconnected file sources staying undecided, native MEL Prepare, a decoder mutex, an invalid decoder mutex, FileMetadata rejecting a negative time and empty outputs, FileMetadata with only the Dolby Vision output, FileMetadata past the last picture, Prepare rejecting missing timestamps and a truncated buffer, Prepare with a negative file time, Prepare after a Profile 7 size change, native Prepare rejecting another device, an undersized texture, NV12, and slice 1, single-layer Prepare, Prepare of NV12 while the mode is unknown, CheckFormat after Disconnect, Prepare after Disconnect, FileMetadata after Disconnect, a combined-track type-63 enhancement wrapper, pixel formats including 16384 and `LONG_MIN` bounds, a truncated `VIDEOINFOHEADER`, a negative width, an unknown format type, `cbFormat` 0, `FORMAT_MPEG2Video`, `VIDEOINFOHEADER` zero size, LAV raw unknown compression, NV12 height -16385, media-type color and field tags, base-layer HDR10 mastering, HDR10+ SEI, Profile 5 RPU, Profile 8 RPU, MPEG-TS HDR10+, held metadata, backward seek, flush, and the empty-stream scan, DvSample transport checks, side-data samples, Dolby Vision RPU bytes, HDR side data, the shader-cache file, settings-journal recovery, statistics order, source codec names, control-channel helpers, field samples, settings bounds including leftover opposite edges, leftover choice values, leftover HDR tuning, black-bar flags, leftover black-bar delay, shader values, path lengths, tonal contrast, extra values, deband highs, scaler blur opposites, scene high, display profile, user shaders, and scaler name length, resize gestures, `.cube` LUT rejection, HDR LUT load, ICC profile load, perceptual ICC intent, CMYK ICC rejection, WCS profile rejection, empty ICC rejection, LUT size 65, missing colour files, LUT value -17, infinite LUT values, a LUT without a size, HDR cube rejects, and ICC header rejects. Renderer comparison, black-bar film tests, the interactive Direct2D UI demo, and the RTX filter scenarios stay on their existing harnesses. Paused-seek and file playback join CTest on x64 when `-DFRANKY_TEST_VIDEO=` names a file and the pinned LAV Filters are present; otherwise those two stay built for the playback harness. Win32 CTest uses the same driver; paused-seek and file playback stay unrun there because the restored LAV Filters are x64.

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

