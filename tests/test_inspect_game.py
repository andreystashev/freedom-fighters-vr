"""Synthetic PE fixtures; no commercial game files required."""

import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import tempfile
import unittest


MODULE_PATH = Path(__file__).resolve().parents[1] / "tools" / "inspect_game.py"
SPEC = importlib.util.spec_from_file_location("inspect_game", MODULE_PATH)
inspector = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(inspector)


def fixture(bits=32):
    data = bytearray(0x800)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 0x80)
    data[0x80:0x84] = b"PE\0\0"
    optional_size = 0xE0 if bits == 32 else 0xF0
    machine = 0x14C if bits == 32 else 0x8664
    struct.pack_into("<HHIIIHH", data, 0x84, machine, 1, 0x12345678, 0, 0, optional_size, 0x102)
    optional = 0x98
    struct.pack_into("<H", data, optional, 0x10B if bits == 32 else 0x20B)
    struct.pack_into("<I", data, optional + 16, 0x1200)
    if bits == 32:
        struct.pack_into("<I", data, optional + 28, 0x400000)
        directory_offset, count_offset = 96, 92
    else:
        struct.pack_into("<Q", data, optional + 24, 0x140000000)
        directory_offset, count_offset = 112, 108
    struct.pack_into("<II", data, optional + 56, 0x2000, 0x200)
    struct.pack_into("<I", data, optional + count_offset, 16)
    struct.pack_into("<II", data, optional + directory_offset + 8, 0x1000, 40)
    section = optional + optional_size
    data[section:section + 8] = b".rdata\0\0"
    struct.pack_into("<IIII", data, section + 8, 0x800, 0x1000, 0x600, 0x200)
    struct.pack_into("<I", data, section + 36, 0x40000040)
    struct.pack_into("<IIIII", data, 0x200, 0x1100, 0, 0, 0x1080, 0x1140)
    data[0x280:0x289] = b"d3d8.dll\0"
    thunk_format = "<III" if bits == 32 else "<QQQ"
    struct.pack_into(thunk_format, data, 0x300, 0x1180, (1 << (bits - 1)) | 74, 0)
    struct.pack_into(thunk_format, data, 0x340, 0x1180, 0, 0)
    struct.pack_into("<H", data, 0x380, 7)
    data[0x382:0x391] = b"Direct3DCreate8\0"
    marker = b"Glacier Camera RenderD3D.dll\0"
    data[0x500:0x500 + len(marker)] = marker
    return data


class HeaderAndImportTests(unittest.TestCase):
    def test_pe32_fingerprint_and_named_ordinal_imports(self):
        image = inspector.PEImage(bytes(fixture()))
        result = image.describe()
        self.assertEqual(result["machine"], {"value": 0x14C, "name": "I386"})
        self.assertEqual(result["bits"], 32)
        self.assertEqual(result["image_base"], 0x400000)
        self.assertEqual(result["timestamp"], 0x12345678)
        self.assertEqual(result["sections"][0]["raw_offset"], 0x200)
        self.assertEqual(result["imports"], [{"dll": "d3d8.dll", "functions": [
            {"name": "Direct3DCreate8", "hint": 7}, {"ordinal": 74},
        ]}])

    def test_pe64_import_width_and_image_base(self):
        result = inspector.PEImage(bytes(fixture(64))).describe()
        self.assertEqual(result["bits"], 64)
        self.assertEqual(result["image_base"], 0x140000000)
        self.assertEqual(result["imports"][0]["functions"][1], {"ordinal": 74})

    def test_first_thunk_fallback(self):
        data = fixture()
        struct.pack_into("<I", data, 0x200, 0)
        imports = inspector.PEImage(bytes(data)).imports()
        self.assertEqual(imports[0]["functions"], [{"name": "Direct3DCreate8", "hint": 7}])

    def test_no_import_directory(self):
        data = fixture()
        struct.pack_into("<II", data, 0x98 + 104, 0, 0)
        self.assertEqual(inspector.PEImage(bytes(data)).imports(), [])

    def test_rva_is_not_raw_file_offset(self):
        image = inspector.PEImage(bytes(fixture()))
        self.assertEqual(image.rva_to_offset(0x1180), 0x380)
        self.assertEqual(image.rva_to_offset(0x80), 0x80)
        with self.assertRaisesRegex(inspector.PEError, "unmapped"):
            image.rva_to_offset(0x380)

    def test_virtual_padding_is_not_read_as_file_bytes(self):
        data = fixture()
        image = inspector.PEImage(bytes(data))
        with self.assertRaisesRegex(inspector.PEError, "virtual padding"):
            image.rva_to_offset(0x1700)
        struct.pack_into("<I", data, 0x20C, 0x1700)
        with self.assertRaisesRegex(inspector.PEError, "virtual padding"):
            inspector.PEImage(bytes(data)).imports()

    def test_rva_span_cannot_cross_raw_boundary(self):
        image = inspector.PEImage(bytes(fixture()))
        with self.assertRaisesRegex(inspector.PEError, "crosses raw-data boundary"):
            image.rva_to_offset(0x15FF, 2)

    def test_truncations_fail_without_struct_exceptions(self):
        data = bytes(fixture())
        for size in [0, 1, 63, 64, 0x80, 0x90, 0x100, 0x190, 0x200, 0x7FF]:
            with self.subTest(size=size), self.assertRaises(inspector.PEError):
                inspector.PEImage(data[:size]).describe()

    def test_missing_import_descriptor_terminator(self):
        data = fixture()
        struct.pack_into("<I", data, 0x98 + 108, 20)
        with self.assertRaisesRegex(inspector.PEError, "no terminator"):
            inspector.PEImage(bytes(data)).imports()

    def test_import_name_terminator_must_be_within_section(self):
        data = fixture()
        struct.pack_into("<I", data, 0x20C, 0x15FC)
        data[0x7FC:] = b"ABCD"
        with self.assertRaisesRegex(inspector.PEError, "unterminated"):
            inspector.PEImage(bytes(data)).imports()

    def test_unterminated_import_thunk_fails(self):
        data = fixture()
        struct.pack_into("<I", data, 0x200, 0x15FC)
        struct.pack_into("<I", data, 0x7FC, 0x80000001)
        with self.assertRaisesRegex(inspector.PEError, "virtual padding"):
            inspector.PEImage(bytes(data)).imports()

    def test_import_directory_inconsistent_rva_and_size(self):
        for rva, size in [(0, 40), (0x1000, 0), (0x1000, 19)]:
            data = fixture()
            struct.pack_into("<II", data, 0x98 + 104, rva, size)
            with self.subTest(rva=rva, size=size), self.assertRaisesRegex(inspector.PEError, "invalid import"):
                inspector.PEImage(bytes(data)).imports()

    def test_bad_section_and_directory_counts(self):
        for offset, fmt, value, message in [
            (0x86, "<H", 97, "section count"),
            (0x98 + 92, "<I", 17, "data directories"),
            (0x98 + 0xE0 + 8 + 4, "<I", 0xFFFFFFF0, "overflows"),
        ]:
            data = fixture()
            struct.pack_into(fmt, data, offset, value)
            with self.subTest(message=message), self.assertRaisesRegex(inspector.PEError, message):
                inspector.PEImage(bytes(data))

    def test_ambiguous_header_section_mapping_rejected(self):
        data = fixture()
        struct.pack_into("<I", data, 0x98 + 0xE0 + 12, 0x100)
        image = inspector.PEImage(bytes(data))
        with self.assertRaisesRegex(inspector.PEError, "ambiguous"):
            image.rva_to_offset(0x180)


class ReportAndCLITests(unittest.TestCase):
    def test_fingerprint_hash_and_markers(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "Freedom.exe"
            data = bytes(fixture())
            path.write_bytes(data)
            result = inspector.inspect_file(path)
            self.assertEqual(result["status"], "ok")
            self.assertEqual(result["size"], len(data))
            self.assertEqual(result["sha256"], hashlib.sha256(data).hexdigest())
            self.assertIn({"offset": 0x500, "text": "Glacier Camera RenderD3D.dll"}, result["markers"]["items"])
            self.assertEqual(path.read_bytes(), data)

    def test_malformed_file_retains_hash_and_reports_error(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "broken.dll"
            path.write_bytes(b"MZbroken")
            result = inspector.inspect_file(path)
            self.assertEqual(result["status"], "error")
            self.assertIn("sha256", result)
            self.assertIn("truncated", result["error"])

    def test_recursive_directory_is_sorted_and_deterministic(self):
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder)
            (target / "nested").mkdir()
            (target / "z.DLL").write_bytes(fixture())
            (target / "nested" / "a.exe").write_bytes(fixture())
            (target / "ignore.txt").write_bytes(b"not a PE")
            first = inspector.build_report(target)
            self.assertEqual(first, inspector.build_report(target))
            self.assertEqual([item["path"] for item in first["files"]], ["nested/a.exe", "z.DLL"])

    def test_cli_stdout_and_error_exit_status(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "Freedom.exe"
            path.write_bytes(fixture())
            with contextlib.redirect_stdout(io.StringIO()) as output:
                self.assertEqual(inspector.main([str(path)]), 0)
            self.assertEqual(json.loads(output.getvalue())["files"][0]["status"], "ok")
            path.write_bytes(b"broken")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(inspector.main([str(path)]), 1)

    def test_output_never_overwrites_existing_game_or_report(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "Freedom.exe"
            original = bytes(fixture())
            path.write_bytes(original)
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
                inspector.main([str(path), "--output", str(path)])
            self.assertEqual(error.exception.code, 2)
            self.assertEqual(path.read_bytes(), original)
            destination = Path(folder) / "fingerprint.json"
            self.assertEqual(inspector.main([str(path), "--output", str(destination)]), 0)
            self.assertEqual(json.loads(destination.read_text())["files"][0]["size"], len(original))

    def test_marker_result_limit(self):
        data = b"Camera_marker\0" * (inspector.MAX_MARKERS + 10)
        result = inspector.markers(data)
        self.assertEqual(len(result["items"]), inspector.MAX_MARKERS)


if __name__ == "__main__":
    unittest.main()
