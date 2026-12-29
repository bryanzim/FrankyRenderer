"""Build Inno Setup 7 installers for the MSVC and Clang CMake trees."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import winreg
from pathlib import Path

from package import ROOT, main as package_tree

REPO = ROOT.parent
VERSION = "1.2.8"
ISS = REPO / "installer" / "FrankyRenderer.iss"
COMPILERS = {
    "msvc": {
        "name": "MSVC",
        "app_id": "8F3C2A71-6B14-4E9A-9C2D-7A1E5B84D301",
        "x64": "msvc-x64",
        "win32": "msvc-x86",
    },
    "clang": {
        "name": "Clang",
        "app_id": "2D9E4B60-1C78-4A53-8F06-3B7C9E15A842",
        "x64": "clang-x64",
        "win32": "clang-x86",
    },
}


def cmake_bin(preset: str) -> Path:
    return REPO / "build" / "cmake" / preset / "bin" / "Release"


def find_iscc() -> Path:
    found = shutil.which("ISCC") or shutil.which("iscc")
    if found:
        return Path(found)
    locations = []
    try:
        key = winreg.OpenKey(
            winreg.HKEY_LOCAL_MACHINE,
            r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall",
        )
        index = 0
        while True:
            try:
                name = winreg.EnumKey(key, index)
            except OSError:
                break
            index += 1
            try:
                sub = winreg.OpenKey(key, name)
                display = str(winreg.QueryValueEx(sub, "DisplayName")[0])
                location = str(winreg.QueryValueEx(sub, "InstallLocation")[0])
            except OSError:
                continue
            if display.startswith("Inno Setup 7") and location:
                locations.append(Path(location) / "ISCC.exe")
    except FileNotFoundError:
        pass
    locations.extend(
        [
            Path(r"C:\Inno Setup 7\ISCC.exe"),
            Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Inno Setup 7" / "ISCC.exe",
            Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Inno Setup 7" / "ISCC.exe",
        ]
    )
    for path in locations:
        if path.is_file():
            return path
    raise FileNotFoundError("Inno Setup 7 ISCC.exe was not found. Install Inno Setup 7 first.")


def ffmpeg_licenses(path: Path) -> Path:
    if path.is_dir() and any(path.iterdir()):
        return path
    return ROOT / "deps" / "lavffmpeg" / "licenses"


def stage_compiler(tag: str, stage: Path) -> None:
    info = COMPILERS[tag]
    x64 = cmake_bin(info["x64"])
    win32 = cmake_bin(info["win32"])
    if not (x64 / "FrankyRenderer.ax").is_file():
        raise FileNotFoundError(f"Build {info['x64']} first: missing {x64 / 'FrankyRenderer.ax'}")
    if stage.exists():
        shutil.rmtree(stage)
    package_tree(stage, x64)
    if (win32 / "FrankyRenderer.ax").is_file():
        package_tree(
            stage / "win32",
            win32,
            msys_licenses=ROOT / "deps" / "msys" / "mingw32" / "share" / "licenses",
            ffmpeg_licenses=ffmpeg_licenses(ROOT / "deps" / "lavffmpeg-win32" / "licenses"),
            packages_lock=ROOT / "deps" / "packages-win32.lock.json",
        )
    shutil.copy2(REPO / "installer" / "INSTALL.txt", stage / "INSTALL.txt")


def compile_installer(tag: str, stage: Path, output: Path, iscc: Path) -> Path:
    info = COMPILERS[tag]
    output.mkdir(parents=True, exist_ok=True)
    command = [
        str(iscc),
        "--quiet",
        f"/DCompilerName={info['name']}",
        f"/DCompilerTag={tag}",
        f"/DAppId={info['app_id']}",
        f"/DStageDir={stage}",
        f"/DOutputDir={output}",
        f"/DAppVersion={VERSION}",
        str(ISS),
    ]
    subprocess.run(command, check=True)
    setup = output / f"FrankyRenderer-{VERSION}-{tag}-setup.exe"
    if not setup.is_file():
        raise FileNotFoundError(f"Inno Setup did not write {setup}")
    return setup


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", choices=("msvc", "clang", "all"), default="all")
    parser.add_argument("--output", type=Path, default=REPO / "releases" / "installers")
    parser.add_argument("--stage", type=Path, default=REPO / "dist" / "installers")
    args = parser.parse_args()
    tags = ("msvc", "clang") if args.compiler == "all" else (args.compiler,)
    iscc = find_iscc()
    output = args.output.resolve()
    results = []
    for tag in tags:
        stage = args.stage.resolve() / tag
        stage_compiler(tag, stage)
        setup = compile_installer(tag, stage, output, iscc)
        digest = hashlib.sha256(setup.read_bytes()).hexdigest()
        results.append({"compiler": tag, "installer": setup.name, "sha256": digest})
        print("Built", setup)
    (output / "SHA256SUMS.txt").write_text(
        "".join(f"{item['sha256']}  {item['installer']}\n" for item in results),
        encoding="utf-8",
    )
    (output / "installers.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
