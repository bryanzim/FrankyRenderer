# libplacebo 7.420.0 with the renderer patches

FrankyRenderer builds our libplacebo fork at commit
`112a3cffefcf5438746054a5da339db76cf3f50a`. That tree is fork master as of
30 December 2026. It includes the later upstream API 420 motion-estimation and
frame-interpolation work plus the renderer patches already carried on the fork.
The API is 420. The matching DLL is `libplacebo-420.dll`.
Our renderer-side screenshot correction is retained.

## Integration

- `src/deps/libplacebo-source.lock.json` pins the original source archive and SHA-256.
- `src/deps/libplacebo-build.lock.json` pins the local GCC toolchain packages.
- `src/deps/libplacebo-python.lock.json` pins the Meson/glad code-generation tools.
- `python src/Tools/fetch_dependencies.py` restores the runtime dependencies and builds
  libplacebo locally through `src/Tools/build_libplacebo.py`. A verified cache avoids
  rebuilding unchanged inputs. The renderer patches already live on the fork.
  `0008-mingw-dxgi-format-names.patch` and `0009-vulkan-test-prototypes.patch`
  are applied locally. The files in
  `src/deps/patches/libplacebo` are shipped under `licenses/dependencies/libplacebo/patches`.
- `0001-d3d11-dense-uav-slots.patch` numbers D3D11 UAV slots densely. Upstream reused
  the shader binding index, so a compute pass with many inputs (deinterlacing NV12
  with LUTs, at native size) put its output at UAV 8 and failed on feature level
  11_0 devices, which decoders may supply. Check on every update whether upstream
  has fixed this, and remove the patch when it has.
- `0002-error-diffusion-tiles.patch` runs error diffusion in tiles with one work
  group each. Upstream used one work group for the whole image, which kept most of
  the GPU idle for milliseconds per frame, and large kernels or 4K output exceeded
  the shared memory and fell back to Blue Noise. Each tile first runs over a margin
  of its neighbours so the seams stay invisible. Keep it until upstream parallelises.
- `0004-output-size-crop.patch` grows `OUTPUT` for user shader hooks by the part of
  the hooked texture that is cropped away. Shaders like RAVU Zoom scale the whole
  texture to `OUTPUT` size, so with a black bar crop the shown part fell short and
  the main scaler ran again. Keep it while upstream sizes `OUTPUT` from `dst_rect` alone.
  It also keeps `target_size` positive with a turned or mirrored picture (issue 114).
- `0005-frame-mix-dynamic-hdr.patch` leaves the scene's HDR metadata out of the
  conversions that mix two frames. With HDR passed on unchanged and a scene peak
  above the file's peak, upstream tone mapped mixed frames a second time, so they
  were darker and Smooth Motion flickered. `test_input_consistency` checks it.
- `0006-bwdif-still-parts.patch` weaves the two fields in Bwdif where nothing moved
  around a pixel. Upstream only weaves at a difference of exactly zero, which noise
  prevents, so thin still lines (signs, logos, scores) flickered (issue 117).
  It also keeps new pixels within the lines above and below, follows slanted edges
  up to 6 pixels and even sideways movement (news tickers) up to 8 pixels per field.
  Smooth parts finish at once, which pays for these searches.
- `0007-win32-heap-align.patch` keeps libplacebo heap allocations 16-byte aligned
  on Windows. mingw32 `malloc` is only 8-byte aligned, and GCC then stores into
  D3D11 pass objects with `movaps`, which faults. Keep it while Win32 builds use
  that allocator.
- `0008-mingw-dxgi-format-names.patch` names the newer DXGI formats only when the
  MinGW headers declare them. libplacebo 7.420 lists `A4B4G4R4_UNORM` and the
  sampler-feedback formats; the pinned MinGW headers still stop at `V408`.
  This patch is applied locally because it is not yet on the fork.
- `0009-vulkan-test-prototypes.patch` includes `<vulkan/vulkan.h>` before the
  internal headers that define `VK_NO_PROTOTYPES`. The Vulkan test then still
  sees `vkGetInstanceProcAddr` and `vkDestroySurfaceKHR`. This patch is applied
  locally because it is not yet on the fork.
- The matching API-420 headers, DLL and MSVC import definition are used together.
  Packaged `libplacebo-420.dll` retains the user-facing name `VideoProcessing.dll`.
- Frame-mixing timestamps use the upstream double-precision representation.
- Dolby Vision reshape pivots use code / 2^BL_bit_depth, matching the new upstream
  mapping. FEL metadata is still rejected without a decoded enhancement layer.
  This update does not enable FEL decoding in PotPlayer.
- Existing renderer settings and the Ctrl+J shortcut are retained. Newly added
  libplacebo options do not automatically create additional menu controls.

## Release validation on 26 October 2026

- Official release source archive and SHA-256 verified; no upstream source changes.
- Upstream tests: **16 passed, 0 failed, 1 skipped** (surfaceless OpenGL).
  D3D11 and Vulkan GPU tests passed.
- Renderer rebuilt against the matching release headers and runtime.
- Extracted 1.0.6 replacement ZIP passed CPU and GPU screenshot checks while
  playing and paused, CPU/GPU DirectShow regression tests, Smooth Motion,
  concurrent flush, reconnect and settings round trips.
- Bwdif TFF and Yadif BFF both passed exact end-of-stream draining.
- The package still contains 62 installation files and retains the renderer-side
  screenshot fix. This update does not enable additional menu features or FEL decoding.

## Previous snapshot validation on 25 October 2026

- Upstream tests: **16 passed, 0 failed, 1 skipped**. The skipped test is
  surfaceless OpenGL; D3D11 and Vulkan GPU tests passed.
- Clean build from the pinned source/tool locks and unchanged cache restore passed.
- Renderer build, package dependency/name checks and file hashes passed.
- DirectShow CPU and native GPU input, MPC-BE aggregation, reconnect, flush races,
  subtitle lifecycle, temporal frame mixing and settings round trips passed.
- Bwdif TFF and Yadif BFF tests passed, including exact end-of-stream draining.
- Native-HDR signal/metadata tests passed with a mocked driver controller;
  no physical display HDR setter was called.
- RTX pipeline tests, image analysis, tone/gamut controls, clipping protection,
  INI import/export, display profile cancellation/rollback and monitor-change
  detection passed.
- Child-window, keyboard-focus and cursor-lifecycle regression tests passed.
- The 28 original SDR/HDR10/HLG patterns passed CPU/GPU output equality, RGB-level
  conversion and exact settings restoration checks. All 40 independent numeric
  gray/color/PQ checks passed. The results are under the local
  `Renderer-Testbilder/Pruefung/libplacebo-387` directory.
- Python syntax and Git whitespace checks passed.

The native HDR tests establish code/GPU behavior, not the actual HDMI signal at
the user's TV. Real PotPlayer/MPC-BE playback and visual comparison of the changed
tone mapping remain separate user checks. An initial user playback check was
reported successful before preparing release 1.0.5.
