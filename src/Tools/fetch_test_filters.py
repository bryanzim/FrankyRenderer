"""Build the pinned LAV Filters and MPC Video Renderer used by local playback checks.

Tests/test_file_playback.cpp loads LAV Splitter and LAV Video from
src/deps/lavfilters without registering them. Tests/compare_renderers.py loads
MPC Video Renderer from src/deps/mpcvr. Both trees are built from our forks
and are never packaged.
"""

from __future__ import annotations

import json
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
REPO = ROOT.parent
WORK = ROOT / "build" / "test-filters"
LOCK = ROOT / "deps" / "test-filters.lock.json"


def run(command: list[str], cwd: pathlib.Path | None = None, env: dict[str, str] | None = None) -> None:
    subprocess.run(command, cwd=cwd, env=env, check=True)


def restore_missing_submodule(destination: pathlib.Path, name: str) -> None:
    gitlink = subprocess.check_output(
        ["git", "-C", str(destination), "ls-tree", "HEAD", name],
        text=True,
    ).split()
    if len(gitlink) < 3 or gitlink[1] != "commit":
        raise RuntimeError("Missing submodule gitlink for " + name)
    commit = gitlink[2]
    local = REPO.parent / "LAVFilters" / name
    if not (local / ".git").exists() and not (local / ".git").is_file():
        raise RuntimeError(
            name + " commit " + commit + " is unavailable from the submodule remote"
        )
    subprocess.run(["git", "-C", str(local), "cat-file", "-e", commit + "^{commit}"], check=True)
    target = destination / name
    target.mkdir(parents=True, exist_ok=True)
    if not (target / ".git").exists():
        run(["git", "clone", str(local), str(target)])
    run(["git", "-C", str(target), "fetch", str(local), commit])
    run(["git", "-C", str(target), "checkout", "--detach", commit])
    print("Restored", name, "from the local LAV Filters checkout", commit[:12], flush=True)


def update_submodules(destination: pathlib.Path) -> None:
    try:
        run(["git", "-C", str(destination), "submodule", "update", "--init", "--recursive"])
        return
    except subprocess.CalledProcessError:
        restore_missing_submodule(destination, "qsdecoder")
        run(["git", "-C", str(destination), "submodule", "update", "--init", "--recursive"])


def checkout(item: dict) -> pathlib.Path:
    destination = WORK / item["folder"]
    if destination.exists() and (destination / ".git").exists():
        commit = subprocess.check_output(["git", "-C", str(destination), "rev-parse", "HEAD"], text=True).strip()
        if commit == item["commit"]:
            update_submodules(destination)
            return destination
        shutil.rmtree(destination)
    WORK.mkdir(parents=True, exist_ok=True)
    run(["git", "clone", "--filter=blob:none", item["repository"], str(destination)])
    run(["git", "-C", str(destination), "checkout", "--detach", item["commit"]])
    update_submodules(destination)
    head = subprocess.check_output(["git", "-C", str(destination), "rev-parse", "HEAD"], text=True).strip()
    if head != item["commit"]:
        raise RuntimeError(item["package"] + " checkout does not match the pinned commit")
    return destination


def vs_installation() -> pathlib.Path:
    vswhere = pathlib.Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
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
        raise RuntimeError("Visual Studio with the MSVC x64 toolset was not found")
    return pathlib.Path(root)


def cmake_generator() -> str:
    help_text = subprocess.check_output(["cmake", "--help"], text=True)
    version = subprocess.check_output(
        [
            str(
                pathlib.Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
                / "Microsoft Visual Studio"
                / "Installer"
                / "vswhere.exe"
            ),
            "-latest",
            "-products",
            "*",
            "-requires",
            "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
            "-property",
            "installationVersion",
        ],
        text=True,
    ).strip()
    major = version.split(".", 1)[0]
    for line in help_text.splitlines():
        if line.strip().startswith(f"Visual Studio {major} "):
            return line.split("=", 1)[0].strip().lstrip("* ").strip()
    raise RuntimeError("CMake has no generator for Visual Studio " + major)


def copy_tree_contents(source: pathlib.Path, destination: pathlib.Path) -> None:
    if destination.exists():
        shutil.rmtree(destination)
    destination.mkdir(parents=True)
    for path in source.iterdir():
        target = destination / path.name
        if path.is_dir():
            shutil.copytree(path, target)
        else:
            shutil.copy2(path, target)


def build_lavfilters(source: pathlib.Path, destination: pathlib.Path, commit: str) -> None:
    marker = destination / ".commit"
    if (
        marker.is_file()
        and marker.read_text(encoding="ascii").strip() == commit
        and (destination / "LAVSplitter.ax").is_file()
        and (destination / "LAVVideo.ax").is_file()
        and (destination / "include" / "LAVSplitterSettings.h").is_file()
    ):
        print("Restored LAV Filters", commit[:12], flush=True)
        return
    build = source / "build-franky"
    run(["cmake", "-S", str(source), "-B", str(build), "-DLAV_BUILD_ALL=ON"])
    run(["cmake", "--build", str(build), "--config", "Release", "--target", "lav-msvc-x64"])
    staged = source / "dist" / "msvc" / "x64"
    if not (staged / "LAVSplitter.ax").is_file() or not (staged / "LAVVideo.ax").is_file():
        raise FileNotFoundError("LAV Filters x64 outputs were not produced")
    copy_tree_contents(staged, destination)
    shutil.copytree(source / "include", destination / "include", dirs_exist_ok=True)
    marker.write_text(commit + "\n", encoding="ascii")
    print("Built LAV Filters", commit[:12], flush=True)


def build_mpcvr(source: pathlib.Path, destination: pathlib.Path, commit: str) -> None:
    marker = destination / ".commit"
    if marker.is_file() and marker.read_text(encoding="ascii").strip() == commit and (destination / "MpcVideoRenderer64.ax").is_file():
        print("Restored MPC Video Renderer", commit[:12], flush=True)
        return
    vsdev = vs_installation() / "Common7" / "Tools" / "VsDevCmd.bat"
    command = (
        f'call "{vsdev}" -arch=amd64 && '
        f'msbuild "{source / "MpcVideoRenderer.sln"}" /nologo /m /p:Configuration=Release /p:Platform=x64'
    )
    subprocess.run(command, cwd=source, shell=True, check=True)
    built = source / "_bin" / "Filter_x64" / "MpcVideoRenderer64.ax"
    if not built.is_file():
        raise FileNotFoundError("MPC Video Renderer x64 output was not produced")
    destination.mkdir(parents=True, exist_ok=True)
    shutil.copy2(built, destination / "MpcVideoRenderer64.ax")
    license_file = source / "LICENSE.txt"
    if license_file.is_file():
        shutil.copy2(license_file, destination / "LICENSE.txt")
    marker.write_text(commit + "\n", encoding="ascii")
    print("Built MPC Video Renderer", commit[:12], flush=True)


def main() -> int:
    if sys.platform != "win32":
        raise RuntimeError("Test filter restore requires Windows")
    for item in json.loads(LOCK.read_text(encoding="utf-8")):
        source = checkout(item)
        destination = ROOT / "deps" / item["folder"]
        if item["folder"] == "lavfilters":
            build_lavfilters(source, destination, item["commit"])
        elif item["folder"] == "mpcvr":
            build_mpcvr(source, destination, item["commit"])
        else:
            raise ValueError("Unexpected test filter folder: " + item["folder"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
