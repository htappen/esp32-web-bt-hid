#!/usr/bin/env python3
"""Tests for CI/CD workflow, ESP Web Tools flasher assets, and README docs."""

from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

try:
    import yaml  # type: ignore[import-untyped]
except ImportError:  # pragma: no cover - optional dependency in minimal Python envs
    yaml = None

REPO_ROOT = Path(__file__).resolve().parent.parent
WORKFLOW_PATH = REPO_ROOT / ".github" / "workflows" / "build.yml"
MANIFEST_PATH = REPO_ROOT / "docs" / "flasher" / "manifest.json"
FLASHER_HTML_PATH = REPO_ROOT / "docs" / "flasher" / "index.html"
README_PATH = REPO_ROOT / "README.md"


def _check_yaml_structure(text: str) -> None:
    """Perform basic structural sanity checks when PyYAML is not installed."""
    assert text.strip(), "YAML file must not be empty"
    for lineno, line in enumerate(text.splitlines(), start=1):
        assert "\t" not in line, f"Tab indentation found on line {lineno} of YAML"
    for top_key in ("name:", "on:", "permissions:", "jobs:"):
        assert re.search(rf"(?m)^{re.escape(top_key)}", text), (
            f"Missing top-level key {top_key!r}"
        )


class TestFlasherAssets(unittest.TestCase):
    def test_manifest_json_schema_and_values(self) -> None:
        self.assertTrue(MANIFEST_PATH.is_file(), f"Missing {MANIFEST_PATH}")
        data = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))

        self.assertIsInstance(data, dict)
        self.assertIsInstance(data.get("name"), str)
        self.assertTrue(data["name"].strip(), "manifest.json 'name' must be non-empty")
        self.assertIsInstance(data.get("version"), str)
        self.assertTrue(data["version"].strip(), "manifest.json 'version' must be non-empty")
        self.assertEqual(data.get("new_install_improv_wait_time"), 0)

        builds = data.get("builds")
        self.assertIsInstance(builds, list)
        self.assertGreaterEqual(len(builds), 1)

        s3_builds = [b for b in builds if isinstance(b, dict) and b.get("chipFamily") == "ESP32-S3"]
        self.assertEqual(len(s3_builds), 1, "Expected exactly one ESP32-S3 build entry")

        parts = s3_builds[0].get("parts")
        self.assertEqual(len(parts), 1, "Expected single merged factory part at offset 0")
        part = parts[0]
        self.assertEqual(part.get("path"), "esp32-web-bt-hid-factory.bin")
        self.assertFalse(
            part["path"].startswith(("http://", "https://")) or "github.com" in part["path"],
            "manifest.json part path must be a relative same-origin path, not a github.com URL",
        )
        self.assertEqual(part.get("offset"), 0)

    def test_flasher_index_html_content(self) -> None:
        self.assertTrue(FLASHER_HTML_PATH.is_file(), f"Missing {FLASHER_HTML_PATH}")
        html = FLASHER_HTML_PATH.read_text(encoding="utf-8")
        lower = html.lower()

        self.assertIn("esp-web-tools", html)
        self.assertIn("manifest.json", html)
        self.assertIn("esp-web-install-button", html)
        self.assertIn("ESP32-S3-Zero", html)
        self.assertIn("BOOT", html)
        self.assertIn("USB-C", html)
        self.assertTrue(
            "chrome" in lower and "edge" in lower,
            "Flasher page should note Chrome/Edge Web Serial requirement",
        )


class TestGitHubWorkflow(unittest.TestCase):
    def test_workflow_yaml_and_requirements(self) -> None:
        self.assertTrue(WORKFLOW_PATH.is_file(), f"Missing {WORKFLOW_PATH}")
        text = WORKFLOW_PATH.read_text(encoding="utf-8")
        _check_yaml_structure(text)

        def _extract_section(src: str, header_regex: str) -> str:
            m = re.search(header_regex, src, re.MULTILINE)
            self.assertIsNotNone(m, f"Missing section matching {header_regex!r}")
            assert m is not None
            indent = len(m.group(1))
            rest = src[m.end() :]
            lines: list[str] = []
            for line in rest.splitlines():
                if not line.strip():
                    lines.append(line)
                    continue
                curr_indent = len(line) - len(line.lstrip(" "))
                if curr_indent <= indent:
                    break
                lines.append(line)
            return "\n".join(lines)

        if yaml is not None:
            parsed = yaml.safe_load(text)
            self.assertIsInstance(parsed, dict)
            # PyYAML with YAML 1.1 treats unquoted `on:` as boolean True
            on_section = parsed.get("on", parsed.get(True))
            self.assertIsInstance(on_section, dict)
            self.assertIn("push", on_section)
            self.assertIn("pull_request", on_section)
            self.assertIn("workflow_dispatch", on_section)

            self.assertEqual(parsed.get("permissions"), {"contents": "read"})

            jobs = parsed.get("jobs", {})
            self.assertGreaterEqual(len(jobs), 3)

            build_job = jobs.get("build-and-test", {})
            self.assertEqual(
                build_job.get("concurrency"),
                {
                    "group": "ci-${{ github.workflow }}-${{ github.ref }}",
                    "cancel-in-progress": "${{ startsWith(github.ref, 'refs/pull/') }}",
                },
            )
            self.assertNotIn("permissions", build_job)

            release_job = jobs.get("release", {})
            self.assertEqual(release_job.get("permissions"), {"contents": "write"})

            pages_job = jobs.get("deploy-pages", {})
            self.assertEqual(
                pages_job.get("permissions"),
                {"pages": "write", "id-token": "write"},
            )
            self.assertEqual(
                pages_job.get("concurrency"),
                {"group": "pages", "cancel-in-progress": False},
            )
        else:
            self.assertRegex(text, r"(?m)^\s+push:\s*$")
            self.assertRegex(text, r"(?m)^\s+pull_request:\s*$")
            self.assertRegex(text, r"(?m)^\s+workflow_dispatch:\s*$")

            top_perms = _extract_section(text, r"^()permissions:\s*$")
            self.assertRegex(top_perms, r"(?m)^\s+contents:\s*read\s*$")
            self.assertNotIn("write", top_perms)

            build_block = _extract_section(text, r"^(  )build-and-test:\s*$")
            self.assertRegex(build_block, r"(?m)^    concurrency:\s*$")
            self.assertIn("group: ci-${{ github.workflow }}-${{ github.ref }}", build_block)
            self.assertIn("cancel-in-progress: ${{ startsWith(github.ref, 'refs/pull/') }}", build_block)

            release_block = _extract_section(text, r"^(  )release:\s*$")
            self.assertRegex(release_block, r"(?m)^    permissions:\s*$")
            self.assertRegex(release_block, r"(?m)^      contents:\s*write\s*$")

            pages_block = _extract_section(text, r"^(  )deploy-pages:\s*$")
            self.assertRegex(pages_block, r"(?m)^    permissions:\s*$")
            self.assertRegex(pages_block, r"(?m)^      pages:\s*write\s*$")
            self.assertRegex(pages_block, r"(?m)^      id-token:\s*write\s*$")
            self.assertRegex(pages_block, r"(?m)^    concurrency:\s*$")
            self.assertRegex(pages_block, r"(?m)^      group:\s*pages\s*$")
            self.assertRegex(pages_block, r"(?m)^      cancel-in-progress:\s*false\s*$")

        # Required test, build, size-gate, merge, release, and pages steps
        self.assertIn("pio test -e native", text)
        self.assertIn("node --test test/web/hid_protocol.test.mjs", text)
        self.assertIn("python3 -m unittest discover -s scripts -p 'test_*.py'", text)
        self.assertIn("pio run -e esp32-s3-zero", text)
        self.assertIn("1572864", text)
        self.assertIn("scripts/merge_bin.py", text)
        self.assertIn("-DFW_VERSION", text)
        self.assertIn("refs/tags/v", text)
        self.assertIn("firmware.bin", text)
        self.assertIn("esp32-web-bt-hid-factory.bin", text)
        self.assertIn("actions/upload-pages-artifact", text)
        self.assertIn("actions/deploy-pages", text)
        self.assertIn("docs/flasher/index.html", text)
        self.assertIn("manifest.json", text)
        self.assertIn("github-pages", text)


class TestReadme(unittest.TestCase):
    def test_readme_covers_all_required_sections(self) -> None:
        self.assertTrue(README_PATH.is_file(), f"Missing {README_PATH}")
        readme = README_PATH.read_text(encoding="utf-8")
        lower = readme.lower()

        # Quickstart & Flasher URL
        self.assertIn("https://htappen.github.io/esp32-web-bt-hid/", readme)
        self.assertIn("192.168.4.1", readme)
        self.assertIn("esp32-hid.local", readme)
        self.assertIn("ESP32-HID", readme)

        # Flashing options: Web Flasher, PlatformIO CLI, Web OTA (/settings)
        self.assertIn("pio run", readme)
        self.assertIn("/settings", readme)
        self.assertIn("firmware.bin", readme)
        self.assertIn("esp32-web-bt-hid-factory.bin", readme)

        # Shortcuts & capture modes
        self.assertIn("Pointer Lock", readme)
        self.assertIn("Touchpad", readme)
        self.assertRegex(readme, r"Cmd\s*(?:→|->)\s*Ctrl")
        self.assertIn("Ctrl+[", readme)
        self.assertIn("Alt+Backspace", readme)

        # LED color legend matching FR-5.1
        for expected_led in (
            "100 ms",
            "Blinking Purple",
            "200 ms",
            "250 ms",
            "Blinking Amber",
            "500 ms",
            "Solid Green",
            "Pulsing Cyan",
            "Solid Blue",
        ):
            self.assertIn(expected_led, readme, f"Missing LED state {expected_led!r} in README.md")

        # BOOT button controls
        self.assertIn("BOOT", readme)
        self.assertIn("GPIO0", readme)
        self.assertIn("5 s", readme)

        # Security / trusted network disclaimer
        self.assertTrue(
            "trusted" in lower and ("authentication" in lower or "auth" in lower),
            "README.md must include a trusted-network / no-auth security disclaimer",
        )


if __name__ == "__main__":
    unittest.main()
