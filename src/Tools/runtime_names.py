"""Give packaged DLLs explicit names while keeping executable code unchanged.

Win32 MinGW frame registration stores the GCC runtime filename in relocated
code addresses; those addresses may be retargeted when the packaged name is
longer than the original slot.
"""

import pathlib
import re
import struct

import pefile


RUNTIME_NAMES = {
    "avcodec-lav-63.dll": "VideoCodec.dll",
    "avformat-lav-63.dll": "MediaContainer.dll",
    "avutil-lav-61.dll": "MediaUtil.dll",
    "swresample-lav-7.dll": "AudioResampler.dll",
    "libplacebo-420.dll": "VideoProcessing.dll",
    "libdovi.dll": "DolbyVision.dll",
    "dovi.dll": "DolbyVision.dll",
    "libz-1.dll": "Compression.dll",
    "libz.dll": "Compression.dll",
    "liblcms2-2.dll": "ColorManagement.dll",
    "liblcms2.dll": "ColorManagement.dll",
    "lcms2.dll": "ColorManagement.dll",
    "libshaderc_shared.dll": "ShaderCompiler.dll",
    "shaderc_shared.dll": "ShaderCompiler.dll",
    "libspirv-cross-c-shared.dll": "ShaderTranslator.dll",
    "spirv-cross-c-shared.dll": "ShaderTranslator.dll",
    "vulkan-1.dll": "VulkanLoader.dll",
    "libstdc++-6.dll": "CppRuntime.dll",
    "libgcc_s_seh-1.dll": "CompilerRuntime.dll",
    "libgcc_s_dw2-1.dll": "CompilerRuntime.dll",
    "libwinpthread-1.dll": "Threading.dll",
}
# libplacebo imports dovi.dll, while the renderer imports libdovi.dll.
# Both become DolbyVision.dll in a package.
WIN32_IMPORT_ALIASES = {
    "dovi.dll": "DolbyVision.dll",
}
OBSOLETE_RUNTIME_NAMES = frozenset(RUNTIME_NAMES) | {
    "franky." + name.lower() for name in RUNTIME_NAMES.values()
} | {"libplacebo-360.dll", "libplacebo-387.dll", "placeborenderer.ax"}
# Win32 MinGW DWARF unwinding loads this DLL by name, outside the PE import table.
MINGW_FRAME_TABLE = re.compile(
    rb"([A-Za-z0-9._+-]+\.dll)\x00__register_frame_info\x00__deregister_frame_info\x00",
    re.IGNORECASE,
)


def aligned(value, alignment):
    return (value + alignment - 1) // alignment * alignment


def packaged_name(name, aliases=None):
    key = name.lower()
    if aliases and key in aliases:
        return aliases[key]
    return RUNTIME_NAMES.get(key, name)


def _filename_char(value):
    return (48 <= value <= 57) or (97 <= value <= 122) or value in (46, 95, 45)


def _ascii_filename_token(data, start, length):
    if start > 0 and _filename_char(data[start - 1]):
        return False
    end = start + length
    return end >= len(data) or not _filename_char(data[end])


def _utf16_filename_token(data, start, length):
    if start >= 2 and data[start - 1] == 0 and _filename_char(data[start - 2]):
        return False
    end = start + length
    return end + 1 >= len(data) or data[end + 1] != 0 or not _filename_char(data[end])


def _mingw_frame_tables(data, rename, aliases=None):
    tables = []
    for match in MINGW_FRAME_TABLE.finditer(data):
        start = match.start(1)
        if not _ascii_filename_token(data.lower(), start, len(match.group(1))):
            continue
        old = match.group(1).decode("ascii")
        if old.lower() in rename:
            tables.append((start, old, packaged_name(old, aliases)))
    return tables


def _rewrite_slot(data, offset, old, new, source):
    old_bytes = old.encode("ascii") if isinstance(old, str) else old
    new_bytes = new.encode("ascii") if isinstance(new, str) else new
    if len(new_bytes) > len(old_bytes):
        raise ValueError(f"Renamed runtime filename is too long for {source}")
    data[offset:offset + len(old_bytes) + 1] = new_bytes + b"\0" * (len(old_bytes) + 1 - len(new_bytes))


def _pointer_format(pe):
    if pe.FILE_HEADER.Machine == 0x8664:
        return "<Q", 8, 10
    return "<I", 4, 3


def _in_mapped_section(pe, offset):
    for section in pe.sections:
        start = section.PointerToRawData
        size = section.SizeOfRawData
        if start and start <= offset < start + size:
            return True
    return False


def _frame_name_refs(pe, data, string_offset, source):
    rva = pe.get_rva_from_offset(string_offset)
    va = pe.OPTIONAL_HEADER.ImageBase + rva
    layout, size, reloc_type = _pointer_format(pe)
    packed = struct.pack(layout, va)
    refs = []
    if not hasattr(pe, "DIRECTORY_ENTRY_BASERELOC"):
        raise ValueError(f"MinGW frame table is missing relocations: {source}")
    for block in pe.DIRECTORY_ENTRY_BASERELOC:
        for entry in block.entries:
            if entry.type != reloc_type:
                continue
            offset = pe.get_offset_from_rva(entry.rva)
            if data[offset:offset + size] == packed:
                refs.append(offset)
    hits = []
    start = 0
    while True:
        found = data.find(packed, start)
        if found < 0:
            break
        # Debug overlays can contain the same bytes as a relocated VA.
        if _in_mapped_section(pe, found):
            hits.append(found)
        start = found + 1
    if not refs or set(hits) != set(refs):
        raise ValueError(f"Unrecognized MinGW frame-table reference in {source}")
    return refs, size


def _write_verified(pe, data, source, destination, patched=()):
    allowed = set()
    for offset, size in patched:
        allowed.update(range(offset, offset + size))
    with pefile.PE(data=bytes(data)) as result:
        for before, after in zip(pe.sections, result.sections):
            if before.Characteristics & 0x20000000:
                old, new = before.get_data(), after.get_data()
                if old != new:
                    raw = before.PointerToRawData
                    if any(old[index] != new[index] and (raw + index) not in allowed
                           for index in range(min(len(old), len(new)))) or len(old) != len(new):
                        raise ValueError(f"Executable section changed: {source}")
        old_exports = [(s.ordinal, s.name, s.address, s.forwarder)
                       for s in getattr(getattr(pe, "DIRECTORY_ENTRY_EXPORT", None), "symbols", [])]
        new_exports = [(s.ordinal, s.name, s.address, s.forwarder)
                       for s in getattr(getattr(result, "DIRECTORY_ENTRY_EXPORT", None), "symbols", [])]
        if old_exports != new_exports:
            raise ValueError(f"Exported functions changed: {source}")
        struct.pack_into("<I", data, result.OPTIONAL_HEADER.get_field_absolute_offset("CheckSum"),
                         result.generate_checksum())
    destination.write_bytes(data)


def write_packaged_binary(source, destination, aliases=None):
    """Relocate import/export filename strings into a new read-only PE section.

    Keep original offsets intact, including any debug overlay. Refuse signatures,
    unsupported delay imports and filename references outside known PE tables.
    Win32 MinGW frame-registration names are rewritten in place when they fit,
    otherwise the relocated code addresses are retargeted to a new read-only string.
    This deliberately fails closed if a future dependency changes its loading.
    """
    source, destination = pathlib.Path(source), pathlib.Path(destination)
    original = source.read_bytes()
    pe = pefile.PE(data=original)
    try:
        if pe.FILE_HEADER.Machine not in (0x8664, 0x14C):
            raise ValueError(f"Expected x64 or Win32 binary: {source}")
        if pe.OPTIONAL_HEADER.DATA_DIRECTORY[4].Size:
            raise ValueError(f"Cannot rename a signed binary: {source}")
        known_strings = set()
        version_names = set()
        for group in getattr(pe, "FileInfo", []):
            for info in group:
                for table in getattr(info, "StringTable", []):
                    for key in (b"OriginalFilename", b"InternalName"):
                        if key in table.entries_offsets:
                            version_names.add(table.entries_offsets[key][1])
        rename = dict(RUNTIME_NAMES)
        if aliases:
            rename.update({key.lower(): value for key, value in aliases.items()})
        changes = []
        for table in ("DIRECTORY_ENTRY_IMPORT", "DIRECTORY_ENTRY_DELAY_IMPORT"):
            for entry in getattr(pe, table, []):
                field = "Name" if table == "DIRECTORY_ENTRY_IMPORT" else "szName"
                if table == "DIRECTORY_ENTRY_DELAY_IMPORT" and not entry.struct.grAttrs & 1:
                    raise ValueError(f"Unsupported VA-based delay import: {source}")
                known_strings.add(pe.get_offset_from_rva(getattr(entry.struct, field)))
                old = entry.dll.decode("ascii")
                if old.lower() in rename:
                    changes.append((entry.struct, field, packaged_name(old, aliases)))
                    if table == "DIRECTORY_ENTRY_IMPORT":
                        entry.struct.TimeDateStamp = 0
        if hasattr(pe, "DIRECTORY_ENTRY_EXPORT"):
            export = pe.DIRECTORY_ENTRY_EXPORT.struct
            known_strings.add(pe.get_offset_from_rva(export.Name))
            if source.name.lower() in rename:
                changes.append((export, "Name", packaged_name(source.name, aliases)))
        frame_tables = _mingw_frame_tables(original, rename, aliases)
        for offset, _, _ in frame_tables:
            known_strings.add(offset)
        lower = original.lower()
        for old in rename:
            encoded = old.encode("ascii")
            for match in re.finditer(re.escape(encoded), lower):
                if not _ascii_filename_token(lower, match.start(), len(encoded)):
                    continue
                if match.start() not in known_strings:
                    raise ValueError(f"Unrecognized filename reference to {old} in {source}")
            encoded16 = old.encode("utf-16le")
            for match in re.finditer(re.escape(encoded16), lower):
                if not _utf16_filename_token(lower, match.start(), len(encoded16)):
                    continue
                if match.start() not in version_names:
                    raise ValueError(f"Unrecognized UTF-16 filename reference to {old} in {source}")
        if not changes and not frame_tables:
            destination.write_bytes(original)
            return

        inplace_frames = []
        relocated_frames = []
        for offset, old, name in frame_tables:
            if len(name) <= len(old):
                inplace_frames.append((offset, old, name))
            else:
                refs, size = _frame_name_refs(pe, original, offset, source)
                relocated_frames.append((offset, old, name, refs, size))

        # Some FFmpeg builds have no spare section-header slot. Shorter DLL
        # names fit in their existing PE string slots without moving any code.
        slots = [(pe.get_offset_from_rva(getattr(owner, field)),
                  pe.get_string_at_rva(getattr(owner, field)), name.encode("ascii"))
                 for owner, field, name in changes]
        if (not changes or all(len(name) <= len(old) for _, old, name in slots)) and not relocated_frames:
            if changes:
                pe.OPTIONAL_HEADER.DATA_DIRECTORY[11].VirtualAddress = 0
                pe.OPTIONAL_HEADER.DATA_DIRECTORY[11].Size = 0
                data = bytearray(pe.write())
                for offset, old, name in slots:
                    _rewrite_slot(data, offset, old, name, source)
            else:
                data = bytearray(original)
            for offset, old, name in inplace_frames:
                _rewrite_slot(data, offset, old, name, source)
            _write_verified(pe, data, source, destination)
            return

        section_offset = pe.sections[-1].get_file_offset() + 40
        first_data = min(s.PointerToRawData for s in pe.sections if s.PointerToRawData)
        if section_offset + 40 > min(first_data, pe.OPTIONAL_HEADER.SizeOfHeaders):
            raise ValueError(f"No free PE section header: {source}")
        if any(original[section_offset:section_offset + 40]) or pe.FILE_HEADER.NumberOfSections >= 96:
            raise ValueError(f"PE section header is unavailable: {source}")
        section_alignment = pe.OPTIONAL_HEADER.SectionAlignment
        file_alignment = pe.OPTIONAL_HEADER.FileAlignment
        rva = aligned(max(s.VirtualAddress + max(s.Misc_VirtualSize, s.SizeOfRawData) for s in pe.sections),
                      section_alignment)
        raw_offset = aligned(len(original), file_alignment)
        strings = bytearray()
        offsets = {}
        for owner, field, name in changes:
            if name not in offsets:
                offsets[name] = len(strings)
                strings.extend(name.encode("ascii") + b"\0")
            setattr(owner, field, rva + offsets[name])
        for _, _, name, _, _ in relocated_frames:
            if name not in offsets:
                offsets[name] = len(strings)
                strings.extend(name.encode("ascii") + b"\0")
        raw_size = aligned(len(strings), file_alignment)
        pe.FILE_HEADER.NumberOfSections += 1
        pe.OPTIONAL_HEADER.SizeOfImage = aligned(rva + len(strings), section_alignment)
        pe.OPTIONAL_HEADER.SizeOfInitializedData += raw_size
        pe.OPTIONAL_HEADER.DATA_DIRECTORY[11].VirtualAddress = 0  # Discard bound-import cache.
        pe.OPTIONAL_HEADER.DATA_DIRECTORY[11].Size = 0
        data = bytearray(pe.write())
        data[section_offset:section_offset + 40] = struct.pack(
            "<8sIIIIIIHHI", b".frnames", len(strings), rva, raw_size, raw_offset, 0, 0, 0, 0, 0x40000040
        )
        data.extend(b"\0" * (raw_offset - len(data)))
        data.extend(strings)
        data.extend(b"\0" * (raw_size - len(strings)))
        for offset, old, name in inplace_frames:
            _rewrite_slot(data, offset, old, name, source)
        patched = []
        layout, _, _ = _pointer_format(pe)
        for offset, old, name, refs, size in relocated_frames:
            new_va = pe.OPTIONAL_HEADER.ImageBase + rva + offsets[name]
            packed = struct.pack(layout, new_va)
            for ref in refs:
                data[ref:ref + size] = packed
                patched.append((ref, size))
            data[offset:offset + len(old)] = b"\0" * len(old)
        _write_verified(pe, data, source, destination, patched)
    finally:
        pe.close()


def verify_runtime(directory):
    """Reject stale imports and missing renamed dependencies."""
    directory = pathlib.Path(directory)
    expected = {name.lower() for name in RUNTIME_NAMES.values()}
    for path in directory.iterdir():
        if path.suffix.lower() not in (".dll", ".ax"):
            continue
        if path.name.lower() in OBSOLETE_RUNTIME_NAMES:
            raise ValueError(f"Obsolete runtime filename in package: {path}")
        with pefile.PE(str(path)) as pe:
            for table in ("DIRECTORY_ENTRY_IMPORT", "DIRECTORY_ENTRY_DELAY_IMPORT"):
                for entry in getattr(pe, table, []):
                    name = entry.dll.decode("ascii").lower()
                    if name in OBSOLETE_RUNTIME_NAMES:
                        raise ValueError(f"Stale import in {path}: {name}")
                    if name in expected and not (directory / entry.dll.decode("ascii")).is_file():
                        raise ValueError(f"Missing dependency for {path}: {name}")
            for match in MINGW_FRAME_TABLE.finditer(path.read_bytes()):
                name = match.group(1).decode("ascii")
                key = name.lower()
                if key in OBSOLETE_RUNTIME_NAMES:
                    raise ValueError(f"Stale MinGW frame table in {path}: {name}")
                if key in expected and not (directory / name).is_file():
                    raise ValueError(f"Missing dependency for {path}: {name}")
