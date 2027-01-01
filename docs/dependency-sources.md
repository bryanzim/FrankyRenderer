# Runtime dependency sources

libplacebo is built from our fork. FFmpeg, LAV Filters and MPC Video Renderer also come from our forks. The remaining runtime libraries are built from the latest tagged GitHub sources. libplacebo, those libraries and FFmpeg are compiled with MSVC. Git for Windows supplies the FFmpeg configure shell. The local recipes are `src/Tools/build_libplacebo.py` and `src/Tools/build_runtime.py`, with source, compiler and Python tool locks under `src/deps/`. Download links are provided below; the [machine-readable manifest](dependency-sources.json) records the same URLs, sizes and SHA-256 checksums. The [runtime names](runtime-names.md) document the DLL names used in the installation package.

- [libplacebo 7.420.0 with our patches, commit 17b3c33b0cef](https://codeload.github.com/bryanzim/libplacebo/tar.gz/17b3c33b0cefbb172aa24aee1787b7e93a2e90f1)

  SHA-256: `faf5e268c1505b40276b545b646e20b65d2cdb6b843e62d01ac1d150aee7c628`

- [FrankyRenderer FFmpeg, commit 45e1cddaad32](https://github.com/bryanzim/FFmpeg/tree/45e1cddaad326e617f2e158439636127e438de12)

  Used internally for local-file enhancement-layer reading/decoding, without replacing the player's DirectShow decoder. The exact configure options are in [dv-ffmpeg.lock.json](../src/deps/dv-ffmpeg.lock.json); the package includes their original FFmpeg license files under `licenses/ffmpeg`. [Build setup](../src/DolbyVision/BUILD.md) verifies the source revision before generating MSVC import libraries.

- [LAV Filters, commit f7711bc66fc2](https://github.com/bryanzim/LAVFilters/tree/f7711bc66fc2c9d445621664b4550d3cb63bef94)

  Built only for local playback checks. Not packaged.

- [MPC Video Renderer, commit efe41aab96c4](https://github.com/bryanzim/VideoRenderer/tree/efe41aab96c4118c94dd8f9959bdfd3767dbc6c2)

  Built only as the comparison reference. Not packaged.

- [zlib 1.4](https://codeload.github.com/madler/zlib/tar.gz/99623ef7097352da7993ba614161fd6a311e046e)

  SHA-256: `f0d590dd90243a12f551ee13359bf6c634249c55b316fa2b7dbecabe7ae9a904`

- [Little CMS 2.20](https://codeload.github.com/mm2/Little-CMS/tar.gz/7717fce0d85447ef3b2df0cca2e99207c15eeecd)

  SHA-256: `0bb5e2468da857d06218554effb99bb7cef66e85eeda658218283fae99ab99d1`

- [xxHash 0.8.4](https://codeload.github.com/Cyan4973/xxHash/tar.gz/c87183a77d67f7d37e3d2d1b7eaac5e7c695e4f0)

  SHA-256: `ed9fa05b338a5b308eca0c25e93fe4ba8e3adfaa6f94bedf1f39b0a0d1010751`

- [Vulkan-Headers vulkan-sdk-1.4.370.0](https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/ca4ece43971296ea761ab4d80425b2bdc142db71)

  SHA-256: `f8824478c88810ab1430de1a603874158fdcf45ab9784dc4d0c30b693ccede13`

- [Vulkan-Loader vulkan-sdk-1.4.370.0](https://codeload.github.com/KhronosGroup/Vulkan-Loader/tar.gz/664d675319b3b59671709f9af46563ac65a51e6b)

  SHA-256: `15988e8e44367d4051fd4d08455d2662aff5fb96c07d843e66050b942027bef5`

- [SPIRV-Cross vulkan-sdk-1.4.370.0](https://codeload.github.com/KhronosGroup/SPIRV-Cross/tar.gz/9386697ee5848b5244ebd39009568822a9d915bb)

  SHA-256: `092a12319ae7d8d37ed9e98664e14d86e76ca7dcbe511e9deac8f59bb8ef8614`

- [shaderc 2026.5](https://codeload.github.com/google/shaderc/tar.gz/a990be083b48bd2357fe0c2db553ca92ac125494)

  SHA-256: `bd9da3e86f6b36d3ad38daf8571066324fb424e112bf24de137617b0688992cd`

- [libdovi 3.5.0](https://codeload.github.com/quietvoid/dovi_tool/tar.gz/c0de503453dc05ad6de34052c227e9dd5d6391a0)

  SHA-256: `7ac393af08d1d5e19c55d13c366ff1d9a6cf1038f6746d46ebb287cad9b23b0d`

- [mingw-w64-gcc-16.2.0-6.src.tar.zst](https://repo.msys2.org/mingw/sources/mingw-w64-gcc-16.2.0-6.src.tar.zst)

  SHA-256: `a901d8afb78438abcff9ed020cd9aa9431db76de1992171c2454c3c07ad289e8`

- [mingw-w64-winpthreads-14.0.0.r495.g63ebe6cdb-1.src.tar.zst](https://repo.msys2.org/mingw/sources/mingw-w64-winpthreads-14.0.0.r495.g63ebe6cdb-1.src.tar.zst)

  SHA-256: `2e4dcb3933fc2dfbd6939935f601e10ae7f9abad06f0be508e1e152768e3e55b`
