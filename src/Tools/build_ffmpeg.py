"""Build the pinned FFmpeg libraries the renderer uses; do not install anything.

Only what Dolby Vision processing needs is enabled: HEVC decoding (D3D11VA)
for the enhancement layer and MKV/MP4/TS reading. The options are pinned in
deps/dv-ffmpeg.lock.json and shipped with the package. Git for Windows supplies
the configure shell. make and nasm come from deps/ffmpeg-build.lock.json.
FFmpeg itself is compiled with MSVC, matching the LAV Filters native build.
"""

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

from build_libplacebo import cached, digest, short_path
from build_runtime import msvc_environment, native_prefix_for, require_native_runtime

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / "deps" / "dv-ffmpeg.lock.json"
TOOL_LOCKS = [ROOT / "deps" / "ffmpeg-build.lock.json"]
MSVC_BUILD_ID = "msvc-mt"


def git_bash():
    git = shutil.which("git")
    if git:
        for folder in Path(git).resolve().parents:
            if (folder / "bin" / "bash.exe").exists() and (folder / "usr" / "bin").exists():
                return folder
    raise RuntimeError("Git for Windows (bash) is required to configure FFmpeg")


def work_dir(arch):
    if arch == "x64":
        return ROOT / "build" / "ffmpeg-runtime"
    if arch == "win32":
        return ROOT / "build" / "ffmpeg-runtime-win32"
    raise ValueError("Unknown architecture: " + arch)


def unix_path(path):
    text = Path(path).resolve().as_posix()
    if len(text) >= 2 and text[1] == ":":
        return "/" + text[0].lower() + text[2:]
    return text


def find_make(toolchain):
    for name in ("make.exe", "mingw32-make.exe"):
        matches = list(toolchain.rglob(name))
        if matches:
            return matches[0]
    raise FileNotFoundError("FFmpeg make was not restored")


def prepare_zlib(arch, work):
    native = native_prefix_for(arch)
    header = native / "include" / "zlib.h"
    config = native / "include" / "zconf.h"
    static = native / "lib" / "libzs.lib"
    if not header.is_file() or not config.is_file() or not static.is_file():
        raise FileNotFoundError("MSVC zlib is missing; restore runtime libraries first")
    prefix = work / "zlib"
    (prefix / "include").mkdir(parents=True)
    (prefix / "lib").mkdir(parents=True)
    shutil.copy2(header, prefix / "include" / "zlib.h")
    shutil.copy2(config, prefix / "include" / "zconf.h")
    shutil.copy2(static, prefix / "lib" / "zlib.lib")
    return prefix


def configure_options(lock, arch, work):
    options = []
    for option in lock["configure"]:
        if option == "--arch=x86_64" and arch == "win32":
            options.append("--arch=x86")
        else:
            options.append(option)
    include = (work / "zlib" / "include").as_posix()
    lib = (work / "zlib" / "lib").as_posix()
    options += [
        f"--extra-cflags=-MT -I{include}",
        f"--extra-ldflags=-LIBPATH:{lib}",
    ]
    return options


def build(source, arch="x64"):
    """Builds from the pinned source checkout; returns the folder with the DLLs."""
    lock = json.loads(LOCK.read_text())
    key = hashlib.sha256(
        b"".join(p.read_bytes() for p in [LOCK, *TOOL_LOCKS, Path(__file__)]) + arch.encode("ascii")
    ).hexdigest()
    work_root = work_dir(arch)
    output = work_root / "bin"
    stamp = work_root / "completed.json"
    names = [Path(library).name for library in lock["libraries"]]
    if stamp.exists() and all((output / name).exists() for name in names):
        record = json.loads(stamp.read_text())
        if record.get("key") == key and record.get("sha256") == {n: digest(output / n) for n in names}:
            for name in names:
                require_native_runtime(output / name)
            print("Restored pinned FFmpeg", lock["commit"][:12], arch)
            return output

    shutil.rmtree(work_root, ignore_errors=True)
    toolchain = work_root / "toolchain"
    for lock_path in TOOL_LOCKS:
        for item in json.loads(lock_path.read_text()):
            with tarfile.open(cached(item["url"], item["sha256"]), "r:zst") as archive:
                archive.extractall(toolchain, filter="data")
            print("Verified build tool", item["package"], flush=True)
    prepare_zlib(arch, work_root)
    # Build in a copy: configure writes into the tree, and native make needs
    # relative paths inside it.
    shutil.copytree(source, work_root / "src", ignore=shutil.ignore_patterns(".git"))
    (work_root / "tmp").mkdir()

    work = short_path(work_root)
    git = git_bash()
    make = find_make(toolchain)
    environment = msvc_environment(arch)
    environment.update(
        PATH=os.pathsep.join(
            [
                str(make.parent),
                environment.get("PATH", ""),
                str(git / "usr" / "bin"),
            ]
        ),
        TMPDIR=(work / "tmp").as_posix(),
        TMP=str(work / "tmp"),
        TEMP=str(work / "tmp"),
        MSYS2_ARG_CONV_EXCL="*",
        MSYS_NO_PATHCONV="1",
        PKG_CONFIG_LIBDIR=str(work / "zlib" / "lib" / "pkgconfig"),
    )
    options = configure_options(lock, arch, work)
    configure = "./configure " + " ".join("'" + option + "'" for option in options)
    bash = str(git / "bin" / "bash.exe")
    tree = work / "src"
    subprocess.run([bash, "-c", configure], cwd=tree, env=environment, check=True)
    subprocess.run(
        [bash, "-c", f"{unix_path(make)} -j{os.cpu_count() or 4}"],
        cwd=tree,
        env=environment,
        check=True,
    )

    output.mkdir()
    for library in lock["libraries"]:
        built = tree / library
        shutil.copy2(built, output / Path(library).name)
        require_native_runtime(output / Path(library).name)
    stamp.write_text(
        json.dumps(
            dict(key=key, commit=lock["commit"], arch=arch, sha256={n: digest(output / n) for n in names}),
            indent=2,
        )
    )
    # Keep only the result; the build cache stays small.
    for folder in ("toolchain", "src", "tmp", "zlib"):
        shutil.rmtree(work_root / folder, ignore_errors=True)
    print("Built pinned FFmpeg", lock["commit"][:12], arch, flush=True)
    return output
