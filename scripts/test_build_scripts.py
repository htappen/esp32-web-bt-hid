import gzip
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

# Ensure scripts/ is on sys.path so embed_web and merge_bin can be imported directly
SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))


def _parse_c_uint8_array(header_text: str, name: str) -> bytes:
    pattern = rf"const\s+uint8_t\s+{re.escape(name)}\s*\[\s*\]\s*(?:PROGMEM\s*)?=\s*\{{([^}}]*)\}}\s*;"
    m = re.search(pattern, header_text, re.DOTALL)
    if not m:
        raise AssertionError(f"Array {name} not found in header")
    hex_bytes = re.findall(r"0x[0-9a-fA-F]{1,2}", m.group(1))
    return bytes(int(h, 16) for h in hex_bytes)


def _parse_c_len(header_text: str, name: str) -> int:
    m = re.search(rf"const\s+size_t\s+{re.escape(name)}\s*=\s*(\d+)\s*;", header_text)
    if not m:
        raise AssertionError(f"Length constant {name} not found in header")
    return int(m.group(1))


def _make_synthetic_factory_image(
    size: int = 0x20000,
    boot_magic: int = 0xE9,
    part_magic: bytes = b"\xaa\x50",
    app_magic: int = 0xE9,
    chip_id: int = 0x0009,
    app_desc_magic: int = 0xABCD5432,
) -> bytearray:
    buf = bytearray(b"\xff" * size)
    if size > 0x0:
        buf[0x0] = boot_magic
    if size >= 0x8002:
        buf[0x8000:0x8002] = part_magic
    if size > 0x10000:
        buf[0x10000] = app_magic
    if size >= 0x1000E:
        struct.pack_into("<H", buf, 0x1000C, chip_id)
    if size >= 0x10024:
        struct.pack_into("<I", buf, 0x10020, app_desc_magic)
    return buf


class TestEmbedWeb(unittest.TestCase):
    def setUp(self):
        import embed_web
        self.embed_web = embed_web
        self.tmpdir = Path(tempfile.mkdtemp(prefix="test_embed_web_"))
        self.web_dir = self.tmpdir / "web"
        self.inc_dir = self.tmpdir / "include"
        self.web_dir.mkdir(parents=True)
        self.inc_dir.mkdir(parents=True)

    def tearDown(self):
        shutil.rmtree(self.tmpdir, ignore_errors=True)

    def _write_sample_web(self, extra_index_js: str = "", extra_settings: str = ""):
        (self.web_dir / "hid_protocol.js").write_text(
            """// Protocol module
export const HID_ESC = 0x29;
export function encodeKeyDown(code, mods) {
  return new Uint8Array([0x01, code, mods]);
}
const internalHelper = (x) => x + 1;
export { internalHelper };
""",
            encoding="utf-8",
        )
        (self.web_dir / "index.html").write_text(
            f"""<!doctype html>
<html>
<head>
<!-- HTML comment to strip -->
<style>
  /* CSS comment to strip */
  body {{ background: #111; color: #eee; }}
</style>
</head>
<body>
<script type="module">
import * as HidProto from './hid_protocol.js';
const url = 'http://192.168.4.1/settings';
const re = /foo\\/bar\\/http:\\/\\//i;
{extra_index_js}
console.log(HidProto.HID_ESC, url, re);
</script>
</body>
</html>
""",
            encoding="utf-8",
        )
        (self.web_dir / "settings.html").write_text(
            f"""<!doctype html>
<html>
<head>
<!-- Settings comment -->
<style>/* css */ h1 {{ color: #fff; }}</style>
</head>
<body><h1>Settings</h1>{extra_settings}</body>
</html>
""",
            encoding="utf-8",
        )

    def test_inlines_hid_protocol_and_generates_valid_header(self):
        self._write_sample_web()
        out_header = self.inc_dir / "web_assets.h"

        self.embed_web.embed_web_assets(self.tmpdir, out_header)

        self.assertTrue(out_header.exists())
        header_text = out_header.read_text(encoding="utf-8")

        self.assertIn("#pragma once", header_text)
        self.assertIn("#include <cstdint>", header_text)
        self.assertIn("#include <cstddef>", header_text)
        self.assertIn("PROGMEM", header_text)

        idx_gz = _parse_c_uint8_array(header_text, "INDEX_HTML_GZ")
        idx_len = _parse_c_len(header_text, "INDEX_HTML_GZ_LEN")
        set_gz = _parse_c_uint8_array(header_text, "SETTINGS_HTML_GZ")
        set_len = _parse_c_len(header_text, "SETTINGS_HTML_GZ_LEN")

        self.assertEqual(len(idx_gz), idx_len)
        self.assertEqual(len(set_gz), set_len)

        idx_html = gzip.decompress(idx_gz).decode("utf-8")
        set_html = gzip.decompress(set_gz).decode("utf-8")

        # Import statement must be replaced by IIFE wrapping exported symbols
        self.assertNotIn("import * as HidProto from './hid_protocol.js'", idx_html)
        self.assertIn("const HidProto = (() => {", idx_html)
        self.assertRegex(idx_html, r"return\s*\{[^}]*HID_ESC[^}]*encodeKeyDown[^}]*internalHelper[^}]*\}\s*;")
        self.assertNotRegex(idx_html, r"(?m)^\s*export\s+")

        # HTML and CSS comments stripped, JS URLs & regexes preserved
        self.assertNotIn("HTML comment to strip", idx_html)
        self.assertNotIn("CSS comment to strip", idx_html)
        self.assertIn("http://192.168.4.1/settings", idx_html)
        self.assertIn(r"/foo\/bar\/http:\/\//i", idx_html)

        self.assertNotIn("Settings comment", set_html)
        self.assertIn("<h1>Settings</h1>", set_html)

        # Deterministic output check
        out_header_2 = self.inc_dir / "web_assets_2.h"
        self.embed_web.embed_web_assets(self.tmpdir, out_header_2)
        self.assertEqual(header_text, out_header_2.read_text(encoding="utf-8"))

    def test_fails_fast_when_input_files_missing(self):
        self._write_sample_web()
        out_header = self.inc_dir / "web_assets.h"

        for missing in ("hid_protocol.js", "index.html", "settings.html"):
            target = self.web_dir / missing
            backup = target.read_text(encoding="utf-8")
            target.unlink()
            with self.subTest(missing=missing):
                with self.assertRaises(FileNotFoundError):
                    self.embed_web.embed_web_assets(self.tmpdir, out_header)
            target.write_text(backup, encoding="utf-8")

    def test_fails_fast_when_combined_gzipped_size_exceeds_limit(self):
        # Generate incompressible pseudo-random ASCII bytes to exceed 12,288 bytes gzipped
        raw = os.urandom(16000)
        import base64
        incompressible = base64.b64encode(raw).decode("ascii")
        self._write_sample_web(extra_settings=f"<pre>{incompressible}</pre>")
        out_header = self.inc_dir / "web_assets.h"

        with self.assertRaises(ValueError):
            self.embed_web.embed_web_assets(self.tmpdir, out_header)

    def test_inline_hid_protocol_fails_fast_when_import_missing(self):
        with self.assertRaises(ValueError):
            self.embed_web.inline_hid_protocol(
                "<script>console.log('no import');</script>",
                "export const X = 1;",
            )

    def test_inline_hid_protocol_fails_fast_when_residual_import_remains(self):
        html = (
            "<script type=\"module\">\n"
            "import * as HidProto from './hid_protocol.js';\n"
            "import { foo } from './other.js';\n"
            "</script>"
        )
        with self.assertRaises(ValueError):
            self.embed_web.inline_hid_protocol(html, "export const X = 1;")

    def test_minify_html_preserves_css_token_separation_across_lines(self):
        html = (
            "<style>\n"
            "  .box {\n"
            "    border:\n"
            "      1px solid #fff;\n"
            "  }\n"
            "  a\n"
            "  b { color: red; }\n"
            "</style>"
        )
        minified = self.embed_web.minify_html(html)
        self.assertIn("border: 1px solid #fff;", minified)
        self.assertIn("a b { color: red; }", minified)


class TestMergeBin(unittest.TestCase):
    def setUp(self):
        import merge_bin
        self.merge_bin = merge_bin
        self.tmpdir = Path(tempfile.mkdtemp(prefix="test_merge_bin_"))

    def tearDown(self):
        shutil.rmtree(self.tmpdir, ignore_errors=True)

    def _write_image(self, name: str, data: bytearray) -> Path:
        p = self.tmpdir / name
        p.write_bytes(bytes(data))
        return p

    def test_validate_factory_image_accepts_valid_4mb_esp32s3_image(self):
        img = _make_synthetic_factory_image(size=4 * 1024 * 1024)
        p = self._write_image("valid_4mb.bin", img)
        self.merge_bin.validate_factory_image(p)

    def test_validate_factory_image_raises_file_not_found(self):
        with self.assertRaises(FileNotFoundError):
            self.merge_bin.validate_factory_image(self.tmpdir / "does_not_exist.bin")

    def test_validate_factory_image_exact_minimum_size_boundaries(self):
        # 0x10023 (1 byte too short for 4-byte app_desc magic at 0x10020) must be rejected
        too_short = _make_synthetic_factory_image(size=0x10023)
        with self.assertRaises(ValueError):
            self.merge_bin.validate_factory_image(self._write_image("0x10023.bin", too_short))

        # 0x10024 (exact minimum valid size) must be accepted
        exact_min = _make_synthetic_factory_image(size=0x10024)
        self.merge_bin.validate_factory_image(self._write_image("0x10024.bin", exact_min))

    def test_validate_factory_image_rejects_wrong_bootloader_magic(self):
        img = _make_synthetic_factory_image(boot_magic=0x00)
        p = self._write_image("bad_boot.bin", img)
        with self.assertRaises(ValueError):
            self.merge_bin.validate_factory_image(p)

    def test_validate_factory_image_rejects_wrong_partition_magic(self):
        img = _make_synthetic_factory_image(part_magic=b"\xff\xff")
        p = self._write_image("bad_part.bin", img)
        with self.assertRaises(ValueError):
            self.merge_bin.validate_factory_image(p)

    def test_validate_factory_image_rejects_wrong_app_magic(self):
        img = _make_synthetic_factory_image(app_magic=0x00)
        p = self._write_image("bad_app.bin", img)
        with self.assertRaises(ValueError):
            self.merge_bin.validate_factory_image(p)

    def test_validate_factory_image_rejects_wrong_chip_id(self):
        img = _make_synthetic_factory_image(chip_id=0x0000)  # classic ESP32 instead of S3
        p = self._write_image("bad_chip.bin", img)
        with self.assertRaises(ValueError):
            self.merge_bin.validate_factory_image(p)

    def test_validate_factory_image_rejects_missing_app_desc_magic(self):
        img = _make_synthetic_factory_image(app_desc_magic=0xDEADBEEF)
        p = self._write_image("bad_desc.bin", img)
        with self.assertRaises(ValueError):
            self.merge_bin.validate_factory_image(p)

    def test_validate_factory_image_rejects_oversized_image(self):
        img = _make_synthetic_factory_image(size=4 * 1024 * 1024 + 1)
        p = self._write_image("too_big.bin", img)
        with self.assertRaises(ValueError):
            self.merge_bin.validate_factory_image(p)

    def test_validate_factory_image_rejects_truncated_image(self):
        img = _make_synthetic_factory_image(size=0x10010)
        p = self._write_image("truncated.bin", img)
        with self.assertRaises(ValueError):
            self.merge_bin.validate_factory_image(p)

    def test_supports_both_merge_bin_subcommands_with_matching_flags(self):
        expected_flags = {
            "merge-bin": ("--flash-mode", "--flash-freq", "--flash-size"),
            "merge_bin": ("--flash_mode", "--flash_freq", "--flash_size"),
        }
        for subcmd, (mode_f, freq_f, size_f) in expected_flags.items():
            with self.subTest(subcmd=subcmd):
                cmd = self.merge_bin.build_esptool_command(
                    esptool_cmd=["esptool"],
                    subcommand=subcmd,
                    output_path=self.tmpdir / "factory.bin",
                    bootloader_path=self.tmpdir / "bootloader.bin",
                    partitions_path=self.tmpdir / "partitions.bin",
                    boot_app0_path=self.tmpdir / "boot_app0.bin",
                    firmware_path=self.tmpdir / "firmware.bin",
                )
                self.assertIn(subcmd, cmd)
                joined = " ".join(str(x) for x in cmd)
                self.assertIn("--chip esp32s3", joined)
                self.assertIn(f"{mode_f} dio", joined)
                self.assertIn(f"{freq_f} 80m", joined)
                self.assertIn(f"{size_f} 4MB", joined)
                self.assertIn("0x0000", joined)
                self.assertIn("0x8000", joined)
                self.assertIn("0xE000", joined)
                self.assertIn("0x10000", joined)

    def test_find_esptool_probes_candidates_in_priority_order(self):
        pio_core = self.tmpdir / "pio"
        penv_bin = pio_core / "penv" / "bin"
        penv_bin.mkdir(parents=True)
        penv_esptool = penv_bin / "esptool"
        penv_esptool.write_text("", encoding="utf-8")
        penv_python = penv_bin / "python"
        penv_python.write_text("", encoding="utf-8")

        pio_packages = self.tmpdir / "packages"
        tool_dir = pio_packages / "tool-esptoolpy"
        tool_dir.mkdir(parents=True)
        pio_esptool_py = tool_dir / "esptool.py"
        pio_esptool_py.write_text("", encoding="utf-8")

        env_vars = {
            "PLATFORMIO_CORE_DIR": str(pio_core),
            "PLATFORMIO_PACKAGES_DIR": str(pio_packages),
        }

        # Case 1: penv/bin/esptool succeeds on probe
        probed_cmds = []

        def fake_run_penv_ok(cmd, **kwargs):
            probed_cmds.append(cmd)
            return mock.Mock(returncode=0)

        with mock.patch.dict(os.environ, env_vars, clear=False), \
             mock.patch("merge_bin.shutil.which", return_value="/usr/bin/esptool"), \
             mock.patch("merge_bin.subprocess.run", side_effect=fake_run_penv_ok):
            chosen = self.merge_bin.find_esptool()
        self.assertEqual(chosen, [str(penv_esptool)])
        self.assertEqual(probed_cmds[0], [str(penv_esptool), "--help"])

        # Case 2: penv/bin/esptool fails probe, [penv_python, esptool.py] fails probe, PATH succeeds
        probed_cmds.clear()

        def fake_run_fallback_path(cmd, **kwargs):
            probed_cmds.append(cmd)
            if cmd[0] == "/usr/bin/esptool":
                return mock.Mock(returncode=0)
            return mock.Mock(returncode=1)

        with mock.patch.dict(os.environ, env_vars, clear=False), \
             mock.patch("merge_bin.shutil.which", side_effect=lambda n: "/usr/bin/esptool" if n == "esptool" else None), \
             mock.patch("merge_bin.subprocess.run", side_effect=fake_run_fallback_path):
            chosen = self.merge_bin.find_esptool()
        self.assertEqual(chosen, ["/usr/bin/esptool"])
        self.assertEqual(
            [c[:-1] for c in probed_cmds],
            [[str(penv_esptool)], [str(penv_python), str(pio_esptool_py)], ["/usr/bin/esptool"]],
        )

        # Case 3: All candidates fail probe -> raises FileNotFoundError
        with mock.patch.dict(os.environ, env_vars, clear=False), \
             mock.patch("merge_bin.shutil.which", return_value=None), \
             mock.patch("merge_bin.subprocess.run", return_value=mock.Mock(returncode=1)):
            with self.assertRaises(FileNotFoundError):
                self.merge_bin.find_esptool()

    def test_find_boot_app0_honors_platformio_packages_dir(self):
        build_dir = self.tmpdir / "build"
        build_dir.mkdir()
        packages_dir = self.tmpdir / "custom_packages"
        boot_app0 = packages_dir / "framework-arduinoespressif32" / "tools" / "partitions" / "boot_app0.bin"
        boot_app0.parent.mkdir(parents=True)
        boot_app0.write_bytes(b"\x00" * 16)

        with mock.patch.dict(os.environ, {"PLATFORMIO_PACKAGES_DIR": str(packages_dir)}, clear=False):
            found = self.merge_bin.find_boot_app0(build_dir)
        self.assertEqual(found, boot_app0)

    def test_merge_factory_bin_reports_both_primary_and_fallback_errors(self):
        build_dir = self.tmpdir / "build"
        build_dir.mkdir()
        for name in ("bootloader.bin", "partitions.bin", "boot_app0.bin", "firmware.bin"):
            (build_dir / name).write_bytes(b"\x00")

        def fake_run(cmd, **kwargs):
            if "--help" in cmd:
                return mock.Mock(returncode=0, stdout="merge-bin", stderr="")
            if "merge-bin" in cmd:
                return mock.Mock(returncode=2, stdout="", stderr="primary err")
            return mock.Mock(returncode=3, stdout="fallback out", stderr="")

        with mock.patch("merge_bin.find_esptool", return_value=["esptool"]), \
             mock.patch("merge_bin.subprocess.run", side_effect=fake_run):
            with self.assertRaises(RuntimeError) as ctx:
                self.merge_bin.merge_factory_bin(build_dir, self.tmpdir / "out.bin")

        msg = str(ctx.exception)
        self.assertIn("primary err", msg)
        self.assertIn("fallback out", msg)


if __name__ == "__main__":
    unittest.main()
