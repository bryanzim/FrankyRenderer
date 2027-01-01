# Packaged runtime names

Release packages use explicit names for the runtime DLLs. The development SDK
and build output retain the upstream names. `src/Tools/package.py` applies the mapping
through `src/Tools/runtime_names.py` when assembling the installation package.

| Upstream filename | Packaged filename |
|---|---|
| libplacebo-420.dll | VideoProcessing.dll |
| libdovi.dll / dovi.dll | DolbyVision.dll |
| libz-1.dll / libz.dll (Win32) | Compression.dll |
| liblcms2-2.dll / liblcms2.dll / lcms2.dll | ColorManagement.dll |
| libshaderc_shared.dll / shaderc_shared.dll | ShaderCompiler.dll |
| libspirv-cross-c-shared.dll / spirv-cross-c-shared.dll | ShaderTranslator.dll |
| vulkan-1.dll | VulkanLoader.dll |
| libstdc++-6.dll | CppRuntime.dll (packaged only if a library still imports it) |
| libgcc_s_seh-1.dll | CompilerRuntime.dll (packaged only if a library still imports it) |
| libgcc_s_dw2-1.dll (Win32) | CompilerRuntime.dll (packaged only if a library still imports it) |
| libwinpthread-1.dll | Threading.dll (packaged only if a library still imports it) |
| avcodec-lav-63.dll | VideoCodec.dll |
| avformat-lav-63.dll | MediaContainer.dll |
| avutil-lav-61.dll | MediaUtil.dll |
| swresample-lav-7.dll | AudioResampler.dll |

The package transformation updates recognized PE filename tables, using a
read-only section or available space in existing filename slots, and updates
import, delay-import and export filename pointers. Win32 MinGW binaries also
store the GCC runtime filename in a DWARF frame-registration table. That name
is rewritten in place when the packaged name fits; otherwise the relocated
code addresses that load it are retargeted to CompilerRuntime.dll. Other
executable bytes, exported functions, version information and license notices
remain unchanged. Original filenames in version information identify the
upstream libraries. The existing bound-import cache is discarded and the PE
checksum is recalculated.

Packaging rejects signed binaries, unsupported delay imports, insufficient
header space without a safe in-place alternative, and filename literals outside the recognized PE, version and MinGW frame-registration tables.
This requires review if a future upstream library changes its loading behavior.
It also checks that every renamed import resolves within the package and that
no old runtime filenames remain in the installation output.

`licenses/runtime-names.json` records the original and packaged filenames and
SHA-256 hashes of every included binary, including the renderer. Dependency
versions, official sources and license notices remain documented separately in
`licenses/packages.lock.json`, `licenses/runtime-sources.lock.json`,
`licenses/libplacebo-source.lock.json`, `THIRD_PARTY.md` and the dependency
license folder.
