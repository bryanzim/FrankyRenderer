"""Build the pinned runtime libraries from tagged GitHub sources.

Little CMS, xxHash, Vulkan-Headers, Vulkan-Loader, SPIRV-Cross, shaderc and
libdovi are compiled with MSVC. zlib is also built with MSVC for the packaged
DLL, and a MinGW static zlib is kept for the FFmpeg link. The MinGW compiler
stays on the hash-verified MSYS2 toolchain packages.
"""

from __future__ import annotations

import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
CACHE = ROOT / "deps" / "packages"
LOCK = ROOT / "deps" / "runtime-sources.lock.json"
X64_TOOLS = ROOT / "deps" / "libplacebo-build.lock.json"
WORK = ROOT / "build" / "runtime-libs"


def digest(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def cached(url: str, sha256: str, name: str | None = None) -> pathlib.Path:
    CACHE.mkdir(parents=True, exist_ok=True)
    path = CACHE / (name or url.rsplit("/", 1)[1].replace("%2B", "+"))
    if not path.exists():
        temporary = path.with_suffix(path.suffix + ".partial")
        with urllib.request.urlopen(url, timeout=180) as response, temporary.open("wb") as output:
            shutil.copyfileobj(response, output)
        if digest(temporary) != sha256:
            raise ValueError("SHA-256 mismatch: " + path.name)
        temporary.replace(path)
    if digest(path) != sha256:
        raise ValueError("SHA-256 mismatch: " + path.name)
    return path


def load_lock() -> dict[str, dict]:
    return {item["name"]: item for item in json.loads(LOCK.read_text(encoding="utf-8"))}


def sources() -> dict[str, dict]:
    return load_lock()


def prefix_for(arch: str) -> pathlib.Path:
    return ROOT / "deps" / "msys" / ("ucrt64" if arch == "x64" else "mingw32")


def native_prefix_for(arch: str) -> pathlib.Path:
    return ROOT / "deps" / "native" / arch


def merge_tree(source: pathlib.Path, destination: pathlib.Path) -> None:
    if not source.exists():
        return
    for path in source.rglob("*"):
        if not path.is_file():
            continue
        target = destination / path.relative_to(source)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)


def stamp_path(prefix: pathlib.Path) -> pathlib.Path:
    return prefix / "runtime-sources.stamp"


def build_key() -> str:
    digest_value = hashlib.sha256()
    digest_value.update(LOCK.read_bytes())
    digest_value.update(pathlib.Path(__file__).read_bytes())
    digest_value.update(X64_TOOLS.read_bytes())
    return digest_value.hexdigest()


def is_current(arch: str) -> bool:
    prefix = prefix_for(arch)
    stamp = stamp_path(prefix)
    required = [
        prefix / "bin" / "liblcms2-2.dll",
        prefix / "bin" / "libdovi.dll",
        prefix / "bin" / "libshaderc_shared.dll",
        prefix / "bin" / "libspirv-cross-c-shared.dll",
        prefix / "bin" / "vulkan-1.dll",
        prefix / "include" / "lcms2.h",
        prefix / "include" / "xxhash.h",
        prefix / "include" / "libdovi" / "rpu_parser.h",
        prefix / "include" / "vulkan" / "vulkan.h",
        prefix / "share" / "vulkan" / "registry" / "vk.xml",
        prefix / "lib" / "libz.a",
    ]
    if arch == "win32":
        required.append(prefix / "bin" / "libz-1.dll")
    return stamp.is_file() and stamp.read_text(encoding="ascii").strip() == build_key() and all(
        path.is_file() for path in required
    )


def restore_x64_toolchain() -> pathlib.Path:
    toolchain = WORK / "x64-toolchain"
    gcc = toolchain / "ucrt64" / "bin" / "gcc.exe"
    ninja = toolchain / "ucrt64" / "bin" / "ninja.exe"
    zlib = toolchain / "ucrt64" / "bin" / "zlib1.dll"
    if gcc.is_file() and ninja.is_file() and zlib.is_file():
        return toolchain / "ucrt64"
    for item in json.loads(X64_TOOLS.read_text(encoding="utf-8")):
        package = cached(item["url"], item["sha256"])
        with tarfile.open(package, "r:zst") as archive:
            archive.extractall(toolchain, filter="data")
        print("Verified build tool", item["package"], flush=True)
    if not gcc.is_file() or not ninja.is_file():
        raise RuntimeError("The x64 MinGW toolchain is incomplete")
    return toolchain / "ucrt64"


def host_ninja() -> pathlib.Path:
    candidates = [
        WORK / "x64-toolchain" / "ucrt64" / "bin" / "ninja.exe",
        ROOT / "build" / "libplacebo-runtime" / "toolchain" / "ucrt64" / "bin" / "ninja.exe",
    ]
    for path in candidates:
        if path.is_file():
            return path
    restore_x64_toolchain()
    return WORK / "x64-toolchain" / "ucrt64" / "bin" / "ninja.exe"


def extract_source(item: dict, destination: pathlib.Path) -> pathlib.Path:
    archive = cached(item["url"], item["sha256"], item["name"] + ".tar.gz")
    if destination.exists():
        shutil.rmtree(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    staging = destination.parent / (destination.name + "-extract")
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir()
    with tarfile.open(archive, "r:gz") as package:
        package.extractall(staging, filter="data")
    extracted = next(path for path in staging.iterdir() if path.is_dir())
    last_error = None
    for _ in range(8):
        try:
            if destination.exists():
                shutil.rmtree(destination)
            shutil.copytree(extracted, destination)
            last_error = None
            break
        except OSError as error:
            last_error = error
            time.sleep(0.5)
    if last_error is not None:
        raise last_error
    shutil.rmtree(staging, ignore_errors=True)
    return destination


def copy_license(source: pathlib.Path, prefix: pathlib.Path, name: str) -> None:
    notices = prefix / "share" / "licenses" / name
    notices.mkdir(parents=True, exist_ok=True)
    for candidate in ("LICENSE", "LICENSE.txt", "LICENSE.md", "COPYING", "COPYING.txt", "copyright"):
        path = source / candidate
        if path.is_file():
            shutil.copy2(path, notices / path.name)
            return
    for path in source.glob("LICENSE*"):
        if path.is_file():
            shutil.copy2(path, notices / path.name)
            return


def find_vsroot() -> pathlib.Path:
    vswhere = pathlib.Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if not vswhere.is_file():
        raise RuntimeError("Visual Studio Installer vswhere.exe was not found")
    root = subprocess.check_output(
        [
            str(vswhere),
            "-latest",
            "-products",
            "*",
            "-requires",
            "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
            "-property",
            "installationPath",
        ],
        text=True,
    ).strip()
    if not root:
        raise RuntimeError("Visual Studio with the MSVC x86/x64 tools was not found")
    return pathlib.Path(root)


def msvc_environment(arch: str) -> dict[str, str]:
    vcvars = find_vsroot() / "VC" / "Auxiliary" / "Build" / "vcvarsall.bat"
    if not vcvars.is_file():
        raise RuntimeError("Visual Studio vcvarsall.bat was not found")
    arch_arg = "x64" if arch == "x64" else "x86"
    completed = subprocess.run(
        f'"{vcvars}" {arch_arg} && set',
        shell=True,
        check=True,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    environment = dict(os.environ)
    for line in completed.stdout.splitlines():
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        environment[key] = value
    if "VCToolsInstallDir" not in environment and "VCTOOLSINSTALLDIR" not in {key.upper() for key in environment}:
        raise RuntimeError("Visual Studio MSVC environment was not loaded")
    return environment


def cmake_build(
    source: pathlib.Path,
    build: pathlib.Path,
    prefix: pathlib.Path,
    compiler: pathlib.Path,
    ninja: pathlib.Path,
    options: list[str],
    static_libstdcxx: bool = False,
) -> None:
    if build.exists():
        shutil.rmtree(build)
    environment = dict(os.environ)
    environment["PATH"] = str(compiler / "bin") + os.pathsep + environment.get("PATH", "")
    environment["CC"] = str(compiler / "bin" / "gcc.exe")
    environment["CXX"] = str(compiler / "bin" / "g++.exe")
    configure = [
        "cmake",
        "-S",
        str(source),
        "-B",
        str(build),
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_INSTALL_PREFIX={prefix}",
        f"-DCMAKE_C_COMPILER={compiler / 'bin' / 'gcc.exe'}",
        f"-DCMAKE_CXX_COMPILER={compiler / 'bin' / 'g++.exe'}",
        f"-DCMAKE_MAKE_PROGRAM={ninja}",
        f"-DCMAKE_PREFIX_PATH={prefix}",
        "-DCMAKE_INSTALL_LIBDIR=lib",
        "-DCMAKE_INSTALL_BINDIR=bin",
        "-DCMAKE_INSTALL_INCLUDEDIR=include",
        *options,
    ]
    if static_libstdcxx:
        configure.append("-DCMAKE_SHARED_LINKER_FLAGS=-static-libstdc++")
    subprocess.run(configure, env=environment, check=True)
    subprocess.run(["cmake", "--build", str(build), "--config", "Release"], env=environment, check=True)
    subprocess.run(["cmake", "--install", str(build), "--config", "Release"], env=environment, check=True)


def cmake_build_msvc(
    source: pathlib.Path,
    build: pathlib.Path,
    prefix: pathlib.Path,
    ninja: pathlib.Path,
    environment: dict[str, str],
    options: list[str],
) -> None:
    if build.exists():
        shutil.rmtree(build)
    configure = [
        "cmake",
        "-S",
        str(source),
        "-B",
        str(build),
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_INSTALL_PREFIX={prefix}",
        "-DCMAKE_C_COMPILER=cl",
        "-DCMAKE_CXX_COMPILER=cl",
        f"-DCMAKE_MAKE_PROGRAM={ninja}",
        f"-DCMAKE_PREFIX_PATH={prefix}",
        "-DCMAKE_INSTALL_LIBDIR=lib",
        "-DCMAKE_INSTALL_BINDIR=bin",
        "-DCMAKE_INSTALL_INCLUDEDIR=include",
        "-DCMAKE_POLICY_DEFAULT_CMP0091=NEW",
        "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded",
        *options,
    ]
    subprocess.run(configure, env=environment, check=True)
    subprocess.run(["cmake", "--build", str(build), "--config", "Release"], env=environment, check=True)
    subprocess.run(["cmake", "--install", str(build), "--config", "Release"], env=environment, check=True)


def require_native_runtime(dll: pathlib.Path) -> None:
    import pefile

    pe = pefile.PE(str(dll), fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"]])
    imports = [entry.dll.decode("ascii").lower() for entry in getattr(pe, "DIRECTORY_ENTRY_IMPORT", [])]
    pe.close()
    blocked = (
        "libstdc++-6.dll",
        "libgcc_s_seh-1.dll",
        "libgcc_s_dw2-1.dll",
        "libwinpthread-1.dll",
        "vcruntime140.dll",
        "vcruntime140_1.dll",
        "msvcp140.dll",
    )
    found = [name for name in blocked if name in imports]
    if found:
        raise RuntimeError(dll.name + " still imports " + ", ".join(found))


def require_static_libstdcxx(dll: pathlib.Path) -> None:
    require_native_runtime(dll)


def first_existing(paths: list[pathlib.Path]) -> pathlib.Path | None:
    for path in paths:
        if path.is_file():
            return path
    return None


def alias_file(source: pathlib.Path, destination: pathlib.Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    if source.resolve() != destination.resolve():
        shutil.copy2(source, destination)


def normalize_zlib(prefix: pathlib.Path) -> None:
    dll = first_existing(
        [
            prefix / "bin" / "libz.dll",
            prefix / "bin" / "zlib.dll",
            prefix / "bin" / "zlib1.dll",
            prefix / "bin" / "libzlib1.dll",
            prefix / "bin" / "libz-1.dll",
        ]
    )
    if dll is None:
        matches = sorted((prefix / "bin").glob("*z*.dll"))
        raise FileNotFoundError("zlib DLL was not installed: " + ", ".join(path.name for path in matches))
    alias_file(dll, prefix / "bin" / "libz-1.dll")
    alias_file(dll, prefix / "bin" / "zlib1.dll")
    static = first_existing(
        [
            prefix / "lib" / "libz.a",
            prefix / "lib" / "libzs.a",
            prefix / "lib" / "libzlibstatic.a",
            prefix / "lib" / "zlibstatic.a",
            prefix / "lib" / "libz.lib",
            prefix / "lib" / "zlibstatic.lib",
        ]
    )
    if static is None:
        raise FileNotFoundError("zlib static library was not installed")
    if static.suffix.lower() == ".a":
        alias_file(static, prefix / "lib" / "libz.a")


def normalize_lcms2(prefix: pathlib.Path) -> None:
    dll = first_existing(
        [
            prefix / "bin" / "lcms2.dll",
            prefix / "bin" / "liblcms2.dll",
            prefix / "bin" / "liblcms2-2.dll",
        ]
    )
    if dll is None:
        raise FileNotFoundError("Little CMS DLL was not installed")
    alias_file(dll, prefix / "bin" / "liblcms2.dll")
    alias_file(dll, prefix / "bin" / "liblcms2-2.dll")
    plugin = first_existing(
        [
            prefix / "bin" / "lcms2_fast_float.dll",
            prefix / "bin" / "liblcms2_fast_float.dll",
            prefix / "bin" / "liblcms2_fast_float-2.dll",
        ]
    )
    if plugin is not None:
        alias_file(plugin, prefix / "bin" / "liblcms2_fast_float-2.dll")


def normalize_shaderc(prefix: pathlib.Path) -> None:
    dll = first_existing(
        [
            prefix / "bin" / "shaderc_shared.dll",
            prefix / "bin" / "libshaderc_shared.dll",
        ]
    )
    if dll is None:
        raise FileNotFoundError("shaderc DLL was not installed")
    alias_file(dll, prefix / "bin" / "libshaderc_shared.dll")


def normalize_spirv_cross(prefix: pathlib.Path) -> None:
    dll = first_existing(
        [
            prefix / "bin" / "spirv-cross-c-shared.dll",
            prefix / "bin" / "libspirv-cross-c-shared.dll",
        ]
    )
    if dll is None:
        raise FileNotFoundError("SPIRV-Cross DLL was not installed")
    alias_file(dll, prefix / "bin" / "libspirv-cross-c-shared.dll")


def cargo_bin() -> pathlib.Path:
    cargo = shutil.which("cargo")
    if cargo:
        return pathlib.Path(cargo)
    fallback = pathlib.Path.home() / ".cargo" / "bin" / "cargo.exe"
    if fallback.is_file():
        return fallback
    raise RuntimeError("Rust cargo is required to build libdovi")


def pin_rustup_toolchain(environment: dict[str, str]) -> None:
    if environment.get("RUSTUP_TOOLCHAIN"):
        return
    rustup = cargo_bin().parent / "rustup.exe"
    if not rustup.is_file():
        return
    active = subprocess.check_output([str(rustup), "show", "active-toolchain"], text=True).split()
    if active:
        environment["RUSTUP_TOOLCHAIN"] = active[0]


def ensure_cargo_c() -> pathlib.Path:
    cargo = cargo_bin()
    cinstall = cargo.parent / "cargo-cinstall.exe"
    if not cinstall.is_file():
        environment = dict(os.environ)
        pin_rustup_toolchain(environment)
        subprocess.run([str(cargo), "install", "cargo-c", "--locked"], env=environment, check=True)
    if not cinstall.is_file():
        raise RuntimeError("cargo-cinstall was not installed")
    return cargo


def rust_target(arch: str) -> str:
    return "x86_64-pc-windows-msvc" if arch == "x64" else "i686-pc-windows-msvc"


def build_libdovi(source: pathlib.Path, prefix: pathlib.Path, environment: dict[str, str], arch: str) -> None:
    cargo = cargo_bin()
    rustup = cargo.parent / "rustup.exe"
    target = rust_target(arch)
    if rustup.is_file():
        subprocess.run([str(rustup), "target", "add", target], check=True)
    ensure_cargo_c()
    environment = dict(environment)
    pin_rustup_toolchain(environment)
    environment["PATH"] = str(cargo.parent) + os.pathsep + environment.get("PATH", "")
    environment["CARGO_TARGET_DIR"] = str(WORK / f"libdovi-{arch}-target")
    rustflags = environment.get("RUSTFLAGS", "").strip()
    static_crt = "-C target-feature=+crt-static"
    environment["RUSTFLAGS"] = (rustflags + " " + static_crt).strip()
    for stale in (prefix / "bin" / "libdovi.dll", prefix / "bin" / "dovi.dll", prefix / "lib" / "dovi.dll"):
        stale.unlink(missing_ok=True)
    subprocess.run(
        [
            str(cargo.parent / "cargo-cinstall.exe"),
            "cinstall",
            "--release",
            "--features",
            "capi",
            "--prefix",
            str(prefix),
            "--target",
            target,
            "--manifest-path",
            str(source / "dolby_vision" / "Cargo.toml"),
        ],
        cwd=source / "dolby_vision",
        env=environment,
        check=True,
    )
    dll = first_existing(
        [
            prefix / "bin" / "dovi.dll",
            prefix / "lib" / "dovi.dll",
            prefix / "bin" / "libdovi.dll",
        ]
    )
    if dll is None:
        raise FileNotFoundError("libdovi DLL was not installed")
    alias_file(dll, prefix / "bin" / "libdovi.dll")
    alias_file(dll, prefix / "bin" / "dovi.dll")
    header = first_existing(
        [
            prefix / "include" / "libdovi" / "rpu_parser.h",
            prefix / "include" / "rpu_parser.h",
        ]
    )
    if header is None:
        raise FileNotFoundError("libdovi header was not installed")
    if header.name == "rpu_parser.h" and header.parent.name != "libdovi":
        destination = prefix / "include" / "libdovi" / "rpu_parser.h"
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(header, destination)


def relax_mingw_static_links(root: pathlib.Path) -> None:
    replacements = (
        ('LINK_FLAGS "-static -static-libgcc -static-libstdc++"', 'LINK_FLAGS "-static-libgcc -static-libstdc++"'),
        ('LINK_FLAGS "-static -static-libgcc"', 'LINK_FLAGS "-static-libgcc"'),
        ("LINK_FLAGS -static -static-libgcc -static-libstdc++", 'LINK_FLAGS "-static-libgcc -static-libstdc++"'),
        ("LINK_FLAGS -static -static-libgcc", 'LINK_FLAGS "-static-libgcc"'),
        ("-static -static-libgcc -static-libstdc++", "-static-libgcc -static-libstdc++"),
        ("-static -static-libgcc", "-static-libgcc"),
    )
    paths = list(root.rglob("CMakeLists.txt"))
    utils = root / "cmake" / "utils.cmake"
    if utils.is_file():
        paths.append(utils)
    for path in paths:
        text = path.read_text(encoding="utf-8")
        updated = text
        for old, new in replacements:
            updated = updated.replace(old, new)
        if updated != text:
            path.write_text(updated, encoding="utf-8")



def prepare_shaderc_tree(work: pathlib.Path, lock: dict[str, dict]) -> pathlib.Path:
    shaderc = extract_source(lock["shaderc"], work / "shaderc")
    third_party = shaderc / "third_party"
    third_party.mkdir(exist_ok=True)
    extract_source(lock["glslang"], third_party / "glslang")
    extract_source(lock["spirv-tools"], third_party / "spirv-tools")
    extract_source(lock["spirv-headers"], third_party / "spirv-headers")
    headers_in_tools = third_party / "spirv-tools" / "external" / "spirv-headers"
    if headers_in_tools.exists():
        shutil.rmtree(headers_in_tools)
    shutil.copytree(third_party / "spirv-headers", headers_in_tools)
    return shaderc


def build(arch: str) -> None:
    if sys.platform != "win32":
        raise RuntimeError("Runtime library builds require Windows")
    if arch not in ("x64", "win32"):
        raise ValueError("Unknown architecture: " + arch)
    prefix = prefix_for(arch)
    prefix.mkdir(parents=True, exist_ok=True)
    if is_current(arch):
        require_native_runtime(prefix / "bin" / "libshaderc_shared.dll")
        require_native_runtime(prefix / "bin" / "libspirv-cross-c-shared.dll")
        require_native_runtime(prefix / "bin" / "liblcms2-2.dll")
        require_native_runtime(prefix / "bin" / "vulkan-1.dll")
        require_native_runtime(prefix / "bin" / "libdovi.dll")
        print("Restored source-built runtime libraries", arch, flush=True)
        return

    lock = load_lock()
    work = WORK / arch
    work.mkdir(parents=True, exist_ok=True)
    compiler = restore_x64_toolchain() if arch == "x64" else prefix
    if not (compiler / "bin" / "gcc.exe").is_file():
        raise RuntimeError("MinGW gcc is missing for " + arch)
    ninja = host_ninja()
    msvc = msvc_environment(arch)
    native = native_prefix_for(arch)
    if native.exists():
        shutil.rmtree(native)
    native.mkdir(parents=True, exist_ok=True)

    zlib = extract_source(lock["zlib"], work / "zlib")
    cmake_build(zlib, work / "zlib-mingw-build", prefix, compiler, ninja, [])
    normalize_zlib(prefix)
    mingw_zlib = prefix / "lib" / "libz.a"
    if not mingw_zlib.is_file():
        raise FileNotFoundError("MinGW zlib static library was not installed")
    saved_zlib = work / "libz.a"
    shutil.copy2(mingw_zlib, saved_zlib)
    copy_license(zlib, prefix, "zlib")

    lcms2 = extract_source(lock["lcms2"], work / "lcms2")
    cmake_build_msvc(
        lcms2,
        work / "lcms2-build",
        native,
        ninja,
        msvc,
        [
            "-DLCMS2_BUILD_TOOLS=OFF",
            "-DLCMS2_BUILD_TESTS=OFF",
            "-DLCMS2_BUILD_JPGICC=OFF",
            "-DLCMS2_BUILD_TIFICC=OFF",
            "-DLCMS2_BUILD_TIFDIFF=OFF",
            "-DLCMS2_WITH_JPEG=OFF",
            "-DLCMS2_WITH_TIFF=OFF",
            "-DLCMS2_WITH_ZLIB=OFF",
            "-DLCMS2_WITH_FASTFLOAT=ON",
        ],
    )
    normalize_lcms2(native)
    require_native_runtime(native / "bin" / "liblcms2-2.dll")
    copy_license(lcms2, native, "lcms2")

    xxhash = extract_source(lock["xxhash"], work / "xxhash")
    cmake_build_msvc(
        xxhash / "build" / "cmake",
        work / "xxhash-build",
        native,
        ninja,
        msvc,
        ["-DBUILD_SHARED_LIBS=OFF", "-DXXHASH_BUILD_XXHSUM=OFF"],
    )
    copy_license(xxhash, native, "xxhash")

    headers = extract_source(lock["vulkan-headers"], work / "vulkan-headers")
    cmake_build_msvc(headers, work / "vulkan-headers-build", native, ninja, msvc, [])
    copy_license(headers, native, "vulkan-headers")

    loader = extract_source(lock["vulkan-loader"], work / "vulkan-loader")
    cmake_build_msvc(
        loader,
        work / "vulkan-loader-build",
        native,
        ninja,
        msvc,
        [
            "-DBUILD_TESTS=OFF",
            "-DUPDATE_DEPS=OFF",
            f"-DVulkanHeaders_DIR={native / 'share' / 'vulkan' / 'registry'}",
            f"-DCMAKE_PREFIX_PATH={native}",
        ],
    )
    require_native_runtime(native / "bin" / "vulkan-1.dll")
    copy_license(loader, native, "vulkan-loader")

    spirv_cross = extract_source(lock["spirv-cross"], work / "spirv-cross")
    cmake_build_msvc(
        spirv_cross,
        work / "spirv-cross-build",
        native,
        ninja,
        msvc,
        [
            "-DSPIRV_CROSS_SHARED=ON",
            "-DSPIRV_CROSS_CLI=OFF",
            "-DSPIRV_CROSS_ENABLE_TESTS=OFF",
            "-DSPIRV_CROSS_ENABLE_GLSL=ON",
            "-DSPIRV_CROSS_ENABLE_HLSL=ON",
        ],
    )
    normalize_spirv_cross(native)
    require_native_runtime(native / "bin" / "libspirv-cross-c-shared.dll")
    copy_license(spirv_cross, native, "spirv-cross")

    shaderc = prepare_shaderc_tree(work, lock)
    cmake_build_msvc(
        shaderc,
        work / "shaderc-build",
        native,
        ninja,
        msvc,
        [
            "-DBUILD_SHARED_LIBS=OFF",
            "-DSHADERC_ENABLE_SHARED_CRT=OFF",
            "-DSHADERC_SKIP_TESTS=ON",
            "-DSHADERC_SKIP_EXAMPLES=ON",
            "-DSHADERC_SKIP_EXECUTABLES=ON",
            "-DSHADERC_SKIP_COPYRIGHT_CHECK=ON",
            "-DSPIRV_SKIP_TESTS=ON",
            "-DSPIRV_SKIP_EXECUTABLES=ON",
        ],
    )
    normalize_shaderc(native)
    require_native_runtime(native / "bin" / "libshaderc_shared.dll")
    copy_license(shaderc, native, "shaderc")
    copy_license(work / "shaderc" / "third_party" / "glslang", native, "glslang")
    copy_license(work / "shaderc" / "third_party" / "spirv-tools", native, "spirv-tools")

    cmake_build_msvc(zlib, work / "zlib-msvc-build", native, ninja, msvc, [])
    normalize_zlib(native)
    zlib_dll = first_existing(
        [
            native / "bin" / "libz-1.dll",
            native / "bin" / "libz.dll",
            native / "bin" / "zlib1.dll",
        ]
    )
    if zlib_dll is None:
        raise FileNotFoundError("MSVC zlib DLL was not installed")
    require_native_runtime(zlib_dll)
    copy_license(zlib, native, "zlib")

    libdovi = extract_source(lock["libdovi"], work / "libdovi")
    build_libdovi(libdovi, native, msvc, arch)
    require_native_runtime(native / "bin" / "libdovi.dll")
    copy_license(libdovi, native, "libdovi")
    copy_license(libdovi / "dolby_vision", native, "libdovi")

    merge_tree(native, prefix)
    shutil.copy2(saved_zlib, prefix / "lib" / "libz.a")
    stamp_path(prefix).write_text(build_key() + "\n", encoding="ascii")
    print("Built runtime libraries from tagged sources", arch, flush=True)


def main() -> int:
    arch = sys.argv[1] if len(sys.argv) > 1 else "x64"
    build(arch)
    return 0


if __name__ == "__main__":
    sys.exit(main())
