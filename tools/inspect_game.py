#!/usr/bin/env python3
"""Read-only, dependency-free PE fingerprints for Freedom Fighters research.

No offsets in this report authorize memory hooks. Hashes describe the exact
files supplied by the user; imports are the static import table, not a claim
about DLLs loaded dynamically at run time.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import sys


MAX_FILE_BYTES = 256 * 1024 * 1024
MAX_SECTIONS = 96
MAX_IMPORT_MODULES = 512
MAX_IMPORT_FUNCTIONS = 8192
MAX_TOTAL_FUNCTIONS = 32768
MAX_STRING_BYTES = 512
MAX_MARKERS = 64
MAX_MARKER_SCAN_BYTES = 32 * 1024 * 1024
MARKER_PATTERN = re.compile(
    rb"glacier|camera|render|direct3d|d3d8|d3d9|dinput|freedom|projection|viewport|fov",
    re.IGNORECASE,
)
ASCII_RUN_PATTERN = re.compile(rb"[\x20-\x7e]{4,512}")
MACHINES = {0x014C: "I386", 0x8664: "AMD64", 0x01C4: "ARMNT", 0xAA64: "ARM64"}


class PEError(ValueError):
    """A malformed or unsupported PE structure, never a guessed mapping."""


class PEImage:
    def __init__(self, data: bytes):
        self.data = data
        self.sections: list[dict] = []
        self._parse_headers()

    def _require(self, offset: int, size: int, label: str) -> None:
        if offset < 0 or size < 0 or offset > len(self.data) - size:
            raise PEError(f"truncated {label} at file offset 0x{offset:x}")

    def _unpack(self, fmt: str, offset: int, label: str):
        self._require(offset, struct.calcsize(fmt), label)
        return struct.unpack_from(fmt, self.data, offset)

    def _parse_headers(self) -> None:
        self._require(0, 64, "DOS header")
        if self.data[:2] != b"MZ":
            raise PEError("missing DOS MZ signature")
        pe_offset = self._unpack("<I", 0x3C, "e_lfanew")[0]
        self._require(pe_offset, 24, "PE signature and COFF header")
        if self.data[pe_offset:pe_offset + 4] != b"PE\0\0":
            raise PEError("missing PE signature")
        coff = pe_offset + 4
        self.machine, section_count, self.timestamp = self._unpack("<HHI", coff, "COFF header")
        optional_size, self.characteristics = self._unpack("<HH", coff + 16, "COFF flags")
        if not 1 <= section_count <= MAX_SECTIONS:
            raise PEError(f"invalid section count {section_count}")
        optional = coff + 20
        self._require(optional, optional_size, "optional header")
        if optional_size < 2:
            raise PEError("missing optional header magic")
        self.magic = self._unpack("<H", optional, "optional header magic")[0]
        if self.magic == 0x10B:
            minimum, directory_offset, count_offset, self.bits = 96, 96, 92, 32
            base_format, base_offset = "<I", 28
        elif self.magic == 0x20B:
            minimum, directory_offset, count_offset, self.bits = 112, 112, 108, 64
            base_format, base_offset = "<Q", 24
        else:
            raise PEError(f"unsupported optional header magic 0x{self.magic:04x}")
        if optional_size < minimum:
            raise PEError("optional header is shorter than its declared PE format")
        self.image_base = self._unpack(base_format, optional + base_offset, "image base")[0]
        self.size_of_image, self.size_of_headers = self._unpack("<II", optional + 56, "image sizes")
        self.entry_point = self._unpack("<I", optional + 16, "entry point")[0]
        if not self.size_of_headers or self.size_of_headers > len(self.data):
            raise PEError("invalid SizeOfHeaders")
        directory_count = self._unpack("<I", optional + count_offset, "directory count")[0]
        if directory_count > (optional_size - directory_offset) // 8:
            raise PEError("data directories extend past the optional header")
        self.import_rva = self.import_size = 0
        if directory_count >= 2:
            self.import_rva, self.import_size = self._unpack(
                "<II", optional + directory_offset + 8, "import directory"
            )
        section_table = optional + optional_size
        self._require(section_table, section_count * 40, "section table")
        if section_table + section_count * 40 > self.size_of_headers:
            raise PEError("section table extends past SizeOfHeaders")
        for index in range(section_count):
            offset = section_table + index * 40
            name = self.data[offset:offset + 8].split(b"\0", 1)[0].decode("ascii", "replace")
            virtual_size, rva, raw_size, raw_offset = self._unpack("<IIII", offset + 8, "section")
            flags = self._unpack("<I", offset + 36, "section characteristics")[0]
            if raw_size:
                self._require(raw_offset, raw_size, f"section {name!r} raw data")
            if rva + max(virtual_size, raw_size) > 0x100000000:
                raise PEError(f"section {name!r} RVA range overflows")
            self.sections.append({
                "name": name, "rva": rva, "virtual_size": virtual_size,
                "raw_offset": raw_offset, "raw_size": raw_size,
                "characteristics": flags,
            })

    def _mapped_range(self, rva: int) -> tuple[int, int]:
        if not 0 <= rva <= 0xFFFFFFFF:
            raise PEError(f"invalid RVA 0x{rva:x}")
        matches = [section for section in self.sections if (
            section["rva"] <= rva < section["rva"] +
            max(section["virtual_size"], section["raw_size"])
        )]
        if rva < self.size_of_headers:
            if matches:
                raise PEError(f"ambiguous header/section RVA 0x{rva:x}")
            return rva, self.size_of_headers - rva
        if len(matches) != 1:
            label = "ambiguous" if matches else "unmapped"
            raise PEError(f"{label} RVA 0x{rva:x}")
        section = matches[0]
        delta = rva - section["rva"]
        if delta >= section["raw_size"]:
            raise PEError(f"RVA 0x{rva:x} points into virtual padding")
        return section["raw_offset"] + delta, section["raw_size"] - delta

    def rva_to_offset(self, rva: int, size: int = 1) -> int:
        offset, available = self._mapped_range(rva)
        if size < 1 or size > available:
            raise PEError(f"RVA span at 0x{rva:x} crosses raw-data boundary")
        self._require(offset, size, "RVA span")
        return offset

    def _cstring(self, rva: int) -> str:
        offset, available = self._mapped_range(rva)
        end = self.data.find(b"\0", offset, offset + min(available, MAX_STRING_BYTES + 1))
        if end < 0:
            raise PEError(f"unterminated/overlong string at RVA 0x{rva:x}")
        if end == offset:
            raise PEError(f"empty import name at RVA 0x{rva:x}")
        return self.data[offset:end].decode("ascii", "replace")

    def imports(self) -> list[dict]:
        if not self.import_rva and not self.import_size:
            return []
        if not self.import_rva or self.import_size < 20:
            raise PEError("invalid import directory RVA/size")
        modules = []
        total_functions = 0
        for index in range(min(self.import_size // 20, MAX_IMPORT_MODULES + 1)):
            offset = self.rva_to_offset(self.import_rva + index * 20, 20)
            descriptor = self._unpack("<IIIII", offset, "import descriptor")
            if not any(descriptor):
                return modules
            if index == MAX_IMPORT_MODULES:
                raise PEError("import module limit exceeded")
            original_thunk, _, _, name_rva, first_thunk = descriptor
            name = self._cstring(name_rva)
            thunk_rva = original_thunk or first_thunk
            if not thunk_rva:
                raise PEError(f"missing import thunk for {name}")
            functions = []
            width = self.bits // 8
            thunk_format = "<I" if self.bits == 32 else "<Q"
            ordinal_mask = 1 << (self.bits - 1)
            for function_index in range(MAX_IMPORT_FUNCTIONS + 1):
                thunk_offset = self.rva_to_offset(thunk_rva + function_index * width, width)
                value = self._unpack(thunk_format, thunk_offset, "import thunk")[0]
                if not value:
                    break
                if function_index == MAX_IMPORT_FUNCTIONS or total_functions == MAX_TOTAL_FUNCTIONS:
                    raise PEError("import function limit exceeded")
                if value & ordinal_mask:
                    functions.append({"ordinal": value & 0xFFFF})
                else:
                    hint_offset = self.rva_to_offset(value, 2)
                    hint = self._unpack("<H", hint_offset, "import hint")[0]
                    functions.append({"name": self._cstring(value + 2), "hint": hint})
                total_functions += 1
            modules.append({"dll": name, "functions": functions})
        raise PEError("import descriptor table has no terminator within directory size")

    def describe(self) -> dict:
        return {
            "machine": {"value": self.machine, "name": MACHINES.get(self.machine, "unknown")},
            "optional_header_magic": self.magic,
            "bits": self.bits,
            "timestamp": self.timestamp,
            "image_base": self.image_base,
            "size_of_image": self.size_of_image,
            "size_of_headers": self.size_of_headers,
            "entry_point_rva": self.entry_point,
            "characteristics": self.characteristics,
            "sections": self.sections,
            "imports": self.imports(),
        }


def markers(data: bytes) -> dict:
    scanned_size = min(len(data), MAX_MARKER_SCAN_BYTES)
    result = []
    # Bounded ASCII runs also bound each result's size and temporary allocation.
    for match in ASCII_RUN_PATTERN.finditer(data, 0, scanned_size):
        value = match.group()
        if MARKER_PATTERN.search(value):
            result.append({"offset": match.start(), "text": value[:256].decode("ascii")})
            if len(result) == MAX_MARKERS:
                break
    return {"scanned_bytes": scanned_size, "limit": MAX_MARKERS, "items": result}


def inspect_file(path: Path, display_path: str | None = None) -> dict:
    report = {"path": display_path if display_path is not None else str(path)}
    try:
        with path.open("rb") as source:
            data = source.read(MAX_FILE_BYTES + 1)
        if len(data) > MAX_FILE_BYTES:
            raise PEError(f"file exceeds size limit ({MAX_FILE_BYTES} bytes)")
        report["size"] = len(data)
        report["sha256"] = hashlib.sha256(data).hexdigest()
        report["pe"] = PEImage(data).describe()
        report["markers"] = markers(data)
        report["status"] = "ok"
    except (OSError, PEError) as error:
        report["status"] = "error"
        report["error"] = str(error)
    return report


def build_report(target: Path) -> dict:
    if target.is_dir():
        paths = sorted(
            (path for path in target.rglob("*") if path.is_file() and path.suffix.lower() in {".exe", ".dll"}),
            key=lambda path: path.relative_to(target).as_posix(),
        )
        files = [inspect_file(path, path.relative_to(target).as_posix()) for path in paths]
    elif target.is_file():
        files = [inspect_file(target, target.name)]
    else:
        raise ValueError(f"target is not an existing file or directory: {target}")
    return {
        "schema_version": 1,
        "target": str(target),
        "scope": "static PE imports and bounded ASCII markers; no runtime hook validation",
        "files": files,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", type=Path, help="game EXE or directory (recursively scans EXE/DLL files)")
    parser.add_argument("--output", type=Path, help="write JSON report here; defaults to stdout")
    arguments = parser.parse_args(argv)
    try:
        report = build_report(arguments.target)
        if not report["files"]:
            parser.error("no EXE/DLL files found")
        output = json.dumps(report, ensure_ascii=False, indent=2) + "\n"
        if arguments.output:
            # Exclusive creation prevents overwriting the game or a prior capture.
            with arguments.output.open("x", encoding="utf-8", newline="\n") as destination:
                destination.write(output)
        else:
            sys.stdout.write(output)
    except (OSError, ValueError) as error:
        parser.exit(2, f"error: {error}\n")
    return 1 if any(item["status"] != "ok" for item in report["files"]) else 0


if __name__ == "__main__":
    raise SystemExit(main())
