"""Run one native FrankyRenderer test under CTest with disposable settings."""

from __future__ import annotations

import argparse
import os
import pathlib
import subprocess
import sys
import uuid
import winreg

SKIP = 77
LIVE_APPLY = {"test_display_profiles", "test_direct2d_page"}


def remove_test_settings(path: str) -> None:
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path, 0, winreg.KEY_ALL_ACCESS) as key:
            while winreg.QueryInfoKey(key)[0]:
                remove_test_settings(path + "\\" + winreg.EnumKey(key, 0))
        winreg.DeleteKey(winreg.HKEY_CURRENT_USER, path)
    except FileNotFoundError:
        pass


def native_args(values: list[str]) -> list[str]:
    resolved: list[str] = []
    for value in values:
        path = pathlib.Path(value)
        resolved.append(str(path.resolve()) if path.exists() else value)
    return resolved


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin-dir", type=pathlib.Path, required=True)
    parser.add_argument("--test", required=True)
    parser.add_argument("--runner", help="kept for CMake presets; CTest runs the native executable")
    parser.add_argument("--skip-unless", type=pathlib.Path, action="append", default=[])
    parser.add_argument("--cwd", type=pathlib.Path)
    parser.add_argument("args", nargs=argparse.REMAINDER)
    options = parser.parse_args()
    extra = native_args(options.args[1:] if options.args[:1] == ["--"] else options.args)
    for required in options.skip_unless:
        if not required.exists():
            print("SKIP missing", required)
            return SKIP

    bin_dir = options.bin_dir.resolve()
    environment = os.environ.copy()
    path_entries = [str(bin_dir)]
    if "--lav" in extra:
        lav_index = extra.index("--lav")
        if lav_index + 1 < len(extra):
            path_entries.append(extra[lav_index + 1])
    environment["PATH"] = os.pathsep.join(path_entries) + os.pathsep + environment.get("PATH", "")
    executable = bin_dir / (options.test + ".exe")
    if not executable.is_file():
        print("FAIL missing", executable)
        return 1
    if options.test == "test_filter_gpu" and "--gpu" not in extra:
        extra = ["--gpu", *extra]
    key = r"Software\PlaceboRendererTest_" + uuid.uuid4().hex
    environment["PLACEBO_RENDERER_TEST_ROOT"] = key
    environment.pop("PLACEBO_RENDERER_TEST_INI", None)
    if options.test in LIVE_APPLY:
        environment.pop("PLACEBO_RENDERER_TEST_DEFER_APPLY", None)
    else:
        environment["PLACEBO_RENDERER_TEST_DEFER_APPLY"] = "1"
    try:
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER, key) as settings:
            winreg.SetValueEx(settings, "AutoHDR", 0, winreg.REG_DWORD, 0)
        completed = subprocess.run(
            [str(executable), *extra],
            env=environment,
            cwd=options.cwd or bin_dir,
        )
        return completed.returncode
    finally:
        remove_test_settings(key)


if __name__ == "__main__":
    sys.exit(main())
