"""Create MSVC import libraries for the restored renderer DLLs."""

from __future__ import annotations

import argparse
import pathlib
import struct
import subprocess
import sys

MACHINES: dict[str, int] = {"x64": 0x8664, "x86": 0x14C}


def u16(data: bytes, offset: int) -> int:
    return struct.unpack_from("<H", data, offset)[0]


def u32(data: bytes, offset: int) -> int:
    return struct.unpack_from("<I", data, offset)[0]


def pe_offset(data: bytes) -> int:
    if data[:2] != b"MZ":
        raise RuntimeError("not a PE file")
    offset = u32(data, 0x3C)
    if data[offset : offset + 4] != b"PE\0\0":
        raise RuntimeError("not a PE file")
    return offset


def machine_of(path: pathlib.Path) -> int:
    data = path.read_bytes()
    return u16(data, pe_offset(data) + 4)


def require_machine(path: pathlib.Path, machine: str) -> None:
    actual = machine_of(path)
    expected = MACHINES[machine]
    if actual != expected:
        raise RuntimeError(f"{path} is machine {actual:#x}, expected {machine}")


def rva_to_offset(data: bytes, pe: int, rva: int) -> int:
    section_count = u16(data, pe + 6)
    optional_size = u16(data, pe + 20)
    section = pe + 24 + optional_size
    for _ in range(section_count):
        virtual_size = u32(data, section + 8)
        virtual_address = u32(data, section + 12)
        raw_size = u32(data, section + 16)
        raw_pointer = u32(data, section + 20)
        span = max(virtual_size, raw_size)
        if virtual_address <= rva < virtual_address + span:
            return raw_pointer + (rva - virtual_address)
        section += 40
    raise RuntimeError(f"RVA {rva:#x} is outside the PE sections")


def export_names(path: pathlib.Path) -> list[tuple[str, bool]]:
    data = path.read_bytes()
    pe = pe_offset(data)
    magic = u16(data, pe + 24)
    directory = pe + 24 + (112 if magic == 0x20B else 96)
    export_rva = u32(data, directory)
    if not export_rva:
        raise RuntimeError(f"{path} has no export table")
    export = rva_to_offset(data, pe, export_rva)
    name_count = u32(data, export + 24)
    functions_rva = u32(data, export + 28)
    names_rva = u32(data, export + 32)
    ordinals_rva = u32(data, export + 36)
    functions = rva_to_offset(data, pe, functions_rva)
    names = rva_to_offset(data, pe, names_rva)
    ordinals = rva_to_offset(data, pe, ordinals_rva)
    section_count = u16(data, pe + 6)
    optional_size = u16(data, pe + 20)
    section = pe + 24 + optional_size
    code_ranges: list[tuple[int, int]] = []
    for _ in range(section_count):
        virtual_address = u32(data, section + 12)
        span = max(u32(data, section + 8), u32(data, section + 16))
        characteristics = u32(data, section + 36)
        if characteristics & 0x20000000:
            code_ranges.append((virtual_address, virtual_address + span))
        section += 40
    exports: list[tuple[str, bool]] = []
    for index in range(name_count):
        name_rva = u32(data, names + index * 4)
        name_at = rva_to_offset(data, pe, name_rva)
        end = data.index(b"\0", name_at)
        name = data[name_at:end].decode("ascii")
        ordinal = u16(data, ordinals + index * 2)
        function_rva = u32(data, functions + ordinal * 4)
        is_code = any(start <= function_rva < stop for start, stop in code_ranges)
        exports.append((name, not is_code))
    return exports


def write_def(dll: pathlib.Path, destination: pathlib.Path) -> None:
    lines = [f"LIBRARY {dll.name}", "EXPORTS"]
    for name, is_data in export_names(dll):
        lines.append(name + (" DATA" if is_data else ""))
    destination.write_text("\n".join(lines) + "\n", encoding="utf-8")


def make_import_lib(libexe: pathlib.Path, definition: pathlib.Path, output: pathlib.Path, machine: str) -> None:
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [str(libexe), "/nologo", f"/def:{definition}", f"/machine:{machine}", f"/out:{output}"],
        check=True,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", choices=sorted(MACHINES), required=True)
    parser.add_argument("--libexe", type=pathlib.Path, required=True)
    parser.add_argument("--msys", type=pathlib.Path, required=True)
    parser.add_argument("--lav", type=pathlib.Path, required=True)
    parser.add_argument("--out", type=pathlib.Path, required=True)
    options = parser.parse_args()

    placebo = options.msys / "bin" / "libplacebo-387.dll"
    if not placebo.is_file():
        raise FileNotFoundError(f"Missing {placebo}")
    require_machine(placebo, options.machine)
    definition = options.out / "libplacebo.def"
    write_def(placebo, definition)
    make_import_lib(options.libexe, definition, options.out / "libplacebo.lib", options.machine)

    for name in ("avformat-lav-63", "avcodec-lav-63", "avutil-lav-61", "libdovi"):
        library = options.lav / "lib" / f"{name}.lib"
        dll = options.lav / "bin" / f"{name}.dll"
        if name == "libdovi" and not dll.is_file():
            dll = options.msys / "bin" / "libdovi.dll"
        if name == "libdovi" and not dll.is_file():
            dll = options.msys / "bin" / "dovi.dll"
        if not library.is_file():
            raise FileNotFoundError(f"Missing {library}")
        if dll.is_file():
            require_machine(dll, options.machine)
        print("Ready", library.name, flush=True)
    print("Prepared", options.machine, "import libraries in", options.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
