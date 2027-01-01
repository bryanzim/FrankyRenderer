"""Restore Win32 libplacebo, mingw32 compiler runtime, source-built libraries, and pinned lavffmpeg.

MSYS2 dropped the CLANG32/UCRT 32-bit environment. Win32 therefore uses the
remaining mingw32 compiler packages plus libraries built from tagged sources.
"""

from __future__ import annotations

import hashlib
import json
import os
import pathlib
import shutil
import stat
import subprocess
import sys
import tarfile
import time
import urllib.request

from build_ffmpeg import MSVC_BUILD_ID, build as build_ffmpeg_runtime
from build_runtime import require_native_runtime

ROOT = pathlib.Path(__file__).resolve().parents[1]
REPO = ROOT.parent
CACHE = ROOT / "deps" / "packages"
MSYS = ROOT / "deps" / "msys" / "mingw32"
LAV = ROOT / "deps" / "lavffmpeg-win32"
WORK = ROOT / "build" / "win32-deps"
LOCK = ROOT / "deps" / "packages-win32.lock.json"
SOURCE = json.loads((ROOT / "deps" / "libplacebo-source.lock.json").read_text(encoding="utf-8"))
FFMPEG_LOCK = json.loads((ROOT / "deps" / "dv-ffmpeg.lock.json").read_text(encoding="utf-8"))
PATCHES = ROOT / "deps" / "patches" / "libplacebo"
HOST_TOOLS = ROOT / "build" / "libplacebo-runtime"


def digest(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def cached(url: str, sha256: str) -> pathlib.Path:
    CACHE.mkdir(parents=True, exist_ok=True)
    path = CACHE / url.rsplit("/", 1)[1].replace("%2B", "+")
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


def extract_package(archive: pathlib.Path, destination: pathlib.Path) -> None:
    destination.mkdir(parents=True, exist_ok=True)
    with tarfile.open(archive, "r:zst") as package:
        package.extractall(destination, filter="data")


def restore_runtime() -> None:
    lock = json.loads(LOCK.read_text(encoding="utf-8"))
    staging = WORK / "msys"
    if staging.exists():
        shutil.rmtree(staging)
    for item in lock:
        package = cached(item["url"], item["sha256"])
        extract_package(package, staging)
        print("Verified", item["package"], flush=True)
    if MSYS.exists():
        shutil.rmtree(MSYS)
    shutil.copytree(staging / "mingw32", MSYS)
    from build_runtime import build as build_runtime
    build_runtime("win32")
    alias_libdovi()


def alias_libdovi() -> None:
    """Keep libdovi.dll in sync with the cargo-cinstall dovi.dll output."""
    source = MSYS / "bin" / "dovi.dll"
    destination = MSYS / "bin" / "libdovi.dll"
    if source.is_file():
        shutil.copy2(source, destination)


def apply_patch(source: pathlib.Path, patch: pathlib.Path) -> None:
    lines = patch.read_text(encoding="ascii").splitlines()
    index = 0
    while index < len(lines):
        if not lines[index].startswith("--- "):
            index += 1
            continue
        target = source / lines[index + 1][4:].split("\t")[0].removeprefix("b/")
        text = target.read_text(encoding="utf-8").split("\n")
        index += 2
        offset = 0
        while index < len(lines) and lines[index].startswith("@@"):
            start = int(lines[index].split()[1].split(",")[0].lstrip("-")) - 1 + offset
            index += 1
            old: list[str] = []
            new: list[str] = []
            while index < len(lines) and lines[index][:1] in (" ", "-", "+", ""):
                if lines[index].startswith("--- "):
                    break
                kind, body = (lines[index][:1] or " "), lines[index][1:]
                if kind != "+":
                    old.append(body)
                if kind != "-":
                    new.append(body)
                index += 1
            if text[start : start + len(old)] != old:
                raise RuntimeError(f"{patch.name} does not apply to {target.name}")
            text[start : start + len(old)] = new
            offset += len(new) - len(old)
        target.write_text("\n".join(text), encoding="utf-8", newline="\n")
    print("Applied libplacebo patch", patch.name, flush=True)


def host_python_tools() -> pathlib.Path:
    tools = HOST_TOOLS / "python-tools"
    jinja = tools / "jinja2"
    glad = tools / "glad"
    if not tools.exists() or not jinja.exists() or not glad.exists():
        raise RuntimeError("Restore x64 libplacebo first so the host Python build tools exist")
    return tools


def selected_patches() -> list[pathlib.Path]:
    if SOURCE.get("patches_applied"):
        return [PATCHES / name for name in SOURCE.get("local_patches") or []]
    return sorted(PATCHES.glob("*.patch"))


def placebo_build_key() -> str:
    digest = hashlib.sha256()
    digest.update(SOURCE["commit"].encode("ascii"))
    digest.update(b"-msvc-cmake")
    for patch in selected_patches():
        digest.update(patch.name.encode("ascii"))
        digest.update(patch.read_bytes())
    return digest.hexdigest()


def placebo_is_current() -> bool:
    dll = MSYS / "bin" / f"libplacebo-{SOURCE['api']}.dll"
    stamp = MSYS / f"libplacebo-{SOURCE['api']}.stamp"
    return dll.is_file() and stamp.is_file() and stamp.read_text(encoding="ascii").strip() == placebo_build_key()


def build_libplacebo() -> None:
    tools = host_python_tools()
    source_archive = cached(SOURCE["url"], SOURCE["sha256"])
    source_dir = WORK / ("libplacebo-" + SOURCE["commit"])
    if source_dir.exists():
        shutil.rmtree(source_dir)
    with tarfile.open(source_archive, "r:gz") as archive:
        archive.extractall(WORK, filter="data")
    for patch in selected_patches():
        apply_patch(source_dir, patch)

    from build_libplacebo import build_cmake

    stage = WORK / "libplacebo-stage"
    from build_runtime import native_prefix_for
    build_cmake("win32", source_dir, WORK / "libplacebo-build", stage, native_prefix_for("win32"), tools)
    shutil.copytree(stage / "include" / "libplacebo", MSYS / "include" / "libplacebo", dirs_exist_ok=True)
    name = f"libplacebo-{SOURCE['api']}.dll"
    shutil.copy2(stage / "bin" / name, MSYS / "bin" / name)
    (MSYS / f"libplacebo-{SOURCE['api']}.stamp").write_text(placebo_build_key() + "\n", encoding="ascii")
    for leftover in MSYS.glob("bin/libplacebo-*.dll"):
        if leftover.name != name:
            leftover.unlink()
    for leftover in MSYS.glob("libplacebo-*.stamp"):
        if leftover.name != f"libplacebo-{SOURCE['api']}.stamp":
            leftover.unlink()
    require_native_runtime(MSYS / "bin" / name)
    print("Built Win32 libplacebo", SOURCE["version"], flush=True)


def remove_tree(path: pathlib.Path) -> None:
    if not path.exists():
        return

    def unlock(function, item, _error):
        os.chmod(item, stat.S_IWRITE)
        function(item)

    last_error = None
    for _ in range(8):
        try:
            shutil.rmtree(path, onexc=unlock)
            return
        except OSError as error:
            last_error = error
            time.sleep(0.5)
    if last_error is not None:
        raise last_error


def ffmpeg_source() -> pathlib.Path:
    destination = WORK / "ffmpeg-src"
    if destination.exists() and (destination / ".git").exists():
        commit = subprocess.check_output(["git", "-C", str(destination), "rev-parse", "HEAD"], text=True).strip()
        remote = subprocess.check_output(["git", "-C", str(destination), "remote", "get-url", "origin"], text=True).strip()
        if commit == FFMPEG_LOCK["commit"] and remote.rstrip("/").removesuffix(".git") == FFMPEG_LOCK["source"].rstrip("/").removesuffix(".git"):
            return destination
        remove_tree(destination)
    subprocess.run(
        ["git", "clone", "--filter=blob:none", FFMPEG_LOCK["source"], str(destination)],
        check=True,
    )
    subprocess.run(["git", "-C", str(destination), "checkout", "--detach", FFMPEG_LOCK["commit"]], check=True)
    return destination


def build_ffmpeg() -> None:
    source = ffmpeg_source()
    runtime = build_ffmpeg_runtime(source, "win32")
    if LAV.exists():
        shutil.rmtree(LAV)
    for name in ("include", "bin", "lib", "licenses"):
        (LAV / name).mkdir(parents=True)
    for directory in ("libavcodec", "libavformat", "libavutil"):
        for path in (source / directory).rglob("*.h"):
            dest = LAV / "include" / path.relative_to(source)
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, dest)
    (LAV / "include" / "libavutil" / "avconfig.h").write_text(
        "#define AV_HAVE_BIGENDIAN 0\n#define AV_HAVE_FAST_UNALIGNED 1\n", encoding="utf-8"
    )
    for library in FFMPEG_LOCK["libraries"]:
        name = pathlib.Path(library).name
        shutil.copy2(runtime / name, LAV / "bin" / name)
        require_native_runtime(LAV / "bin" / name)
    (LAV / ".commit").write_text(FFMPEG_LOCK["commit"] + "\n", encoding="ascii")
    (LAV / ".cflags").write_text(MSVC_BUILD_ID + "\n", encoding="ascii")
    print("Built Win32 lavffmpeg", FFMPEG_LOCK["commit"][:12], flush=True)


def find_libexe() -> str:
    found = shutil.which("lib")
    if found:
        return found
    vswhere = pathlib.Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if vswhere.is_file():
        root = subprocess.check_output(
            [str(vswhere), "-latest", "-products", "*", "-requires",
             "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
            text=True,
        ).strip()
        tools = pathlib.Path(root) / "VC" / "Tools" / "MSVC"
        matches = sorted(tools.glob("*/bin/Hostx64/x64/lib.exe")) + sorted(tools.glob("*/bin/Hostx86/x86/lib.exe"))
        if matches:
            return str(matches[-1])
    raise RuntimeError("Visual Studio lib.exe was not found")


def write_import_libs() -> None:
    libexe = find_libexe()
    sys.path.insert(0, str(ROOT / "Tools"))
    from cmake_import_libs import export_names, require_machine

    def write_def(dll: pathlib.Path, destination: pathlib.Path) -> None:
        require_machine(dll, "x86")
        lines = [f"LIBRARY {dll.name}", "EXPORTS"]
        for name, is_data in export_names(dll):
            lines.append(name + (" DATA" if is_data else ""))
        destination.write_text("\n".join(lines) + "\n", encoding="utf-8")

    alias_libdovi()
    dovi = MSYS / "bin" / "libdovi.dll"
    if not dovi.is_file():
        dovi = MSYS / "bin" / "dovi.dll"
    shutil.copy2(dovi, LAV / "bin" / "libdovi.dll")
    for dll in (
        LAV / "bin" / "avformat-lav-63.dll",
        LAV / "bin" / "avcodec-lav-63.dll",
        LAV / "bin" / "avutil-lav-61.dll",
        LAV / "bin" / "libdovi.dll",
    ):
        definition = LAV / "lib" / (dll.stem + ".def")
        write_def(dll, definition)
        subprocess.run(
            [libexe, "/nologo", f"/def:{definition}", "/machine:x86", f"/out:{definition.with_suffix('.lib')}"],
            check=True,
        )
    print("Wrote Win32 import libraries", flush=True)


def main() -> int:
    if sys.platform != "win32" or sys.version_info < (3, 15):
        raise RuntimeError("Win32 dependency restore requires Windows and CPython 3.15 or later")
    WORK.mkdir(parents=True, exist_ok=True)
    if not (MSYS / "bin" / "gcc.exe").is_file():
        restore_runtime()
    else:
        from build_runtime import build as build_runtime
        build_runtime("win32")
        alias_libdovi()
    if not placebo_is_current():
        build_libplacebo()
    else:
        require_native_runtime(MSYS / "bin" / f"libplacebo-{SOURCE['api']}.dll")
    stamp = LAV / ".commit"
    flags = LAV / ".cflags"
    if (
        not (LAV / "bin" / "avcodec-lav-63.dll").is_file()
        or not stamp.is_file()
        or stamp.read_text(encoding="ascii").strip() != FFMPEG_LOCK["commit"]
        or not flags.is_file()
        or flags.read_text(encoding="ascii").strip() != MSVC_BUILD_ID
    ):
        build_ffmpeg()
    write_import_libs()
    print("Restored Win32 renderer dependencies")
    return 0


if __name__ == "__main__":
    sys.exit(main())
