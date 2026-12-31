#!/usr/bin/env python3
"""Merge ESP32-S3 bootloader, partitions, boot_app0, and firmware into a
4 MB factory flash image and validate all ESP32-S3 image headers.
"""

from __future__ import annotations

import argparse
import glob
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

MAX_FACTORY_IMAGE_BYTES = 4 * 1024 * 1024  # 4 MB
MIN_FACTORY_IMAGE_BYTES = 0x10024

OFFSET_BOOTLOADER = "0x0000"
OFFSET_PARTITIONS = "0x8000"
OFFSET_BOOT_APP0 = "0xE000"
OFFSET_FIRMWARE = "0x10000"

ESP_IMAGE_MAGIC = 0xE9
ESP_PARTITION_MAGIC_BYTES = b"\xaa\x50"
ESP32S3_CHIP_ID = 0x0009
ESP_APP_DESC_MAGIC = 0xABCD5432


def validate_factory_image(path: Path | str) -> None:
    """Validate a merged ESP32-S3 factory image.

    Checks:
    - File exists and total size <= 4 MB (4,194,304 bytes) and >= 0x10024 bytes
    - Bootloader image magic 0xE9 at 0x0000
    - Partition table magic 0xAA50 (bytes AA 50) at 0x8000
    - App image magic 0xE9 at 0x10000
    - ESP32-S3 chip_id 0x0009 (LE uint16) at 0x1000C
    - esp_app_desc_t magic_word 0xABCD5432 (LE uint32) at 0x10020
    """
    img_path = Path(path)
    if not img_path.is_file():
        raise FileNotFoundError(f"Factory image not found: {img_path}")

    size = img_path.stat().st_size
    if size > MAX_FACTORY_IMAGE_BYTES:
        raise ValueError(
            f"Factory image size {size} bytes exceeds 4 MB limit ({MAX_FACTORY_IMAGE_BYTES} bytes)"
        )
    if size < MIN_FACTORY_IMAGE_BYTES:
        raise ValueError(
            f"Factory image size {size} bytes is too small (minimum {MIN_FACTORY_IMAGE_BYTES} bytes)"
        )

    data = img_path.read_bytes()

    if data[0x0000] != ESP_IMAGE_MAGIC:
        raise ValueError(
            f"Invalid bootloader magic at 0x0000: expected 0x{ESP_IMAGE_MAGIC:02X}, got 0x{data[0x0000]:02X}"
        )

    if data[0x8000:0x8002] != ESP_PARTITION_MAGIC_BYTES:
        raise ValueError(
            f"Invalid partition table magic at 0x8000: expected 0xAA50, got 0x{data[0x8000]:02X}{data[0x8001]:02X}"
        )

    if data[0x10000] != ESP_IMAGE_MAGIC:
        raise ValueError(
            f"Invalid app magic at 0x10000: expected 0x{ESP_IMAGE_MAGIC:02X}, got 0x{data[0x10000]:02X}"
        )

    chip_id = struct.unpack_from("<H", data, 0x1000C)[0]
    if chip_id != ESP32S3_CHIP_ID:
        raise ValueError(
            f"Invalid chip_id at 0x1000C: expected 0x{ESP32S3_CHIP_ID:04X} (ESP32-S3), got 0x{chip_id:04X}"
        )

    app_desc_magic = struct.unpack_from("<I", data, 0x10020)[0]
    if app_desc_magic != ESP_APP_DESC_MAGIC:
        raise ValueError(
            f"Invalid esp_app_desc_t magic at 0x10020: expected 0x{ESP_APP_DESC_MAGIC:08X}, got 0x{app_desc_magic:08X}"
        )


def _probe_esptool(cmd: list[str]) -> bool:
    """Return True if candidate command executes `--help` with exit code 0."""
    try:
        probe = subprocess.run(
            [*cmd, "--help"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        return probe.returncode == 0
    except OSError:
        return False


def find_esptool() -> list[str]:
    """Locate a runnable esptool executable or Python invocation by probing candidates."""
    pio_core = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    pio_packages = Path(os.environ.get("PLATFORMIO_PACKAGES_DIR", pio_core / "packages"))
    pio_esptool = pio_packages / "tool-esptoolpy" / "esptool.py"

    candidates: list[list[str]] = []

    # 1. PlatformIO penv esptool binaries
    for penv_bin in (
        pio_core / "penv" / "bin" / "esptool",
        pio_core / "penv" / "Scripts" / "esptool.exe",
    ):
        if penv_bin.is_file():
            candidates.append([str(penv_bin)])

    # 2. PlatformIO penv python + tool-esptoolpy/esptool.py
    if pio_esptool.is_file():
        for penv_py in (
            pio_core / "penv" / "bin" / "python",
            pio_core / "penv" / "Scripts" / "python.exe",
        ):
            if penv_py.is_file():
                candidates.append([str(penv_py), str(pio_esptool)])

    # 3. esptool / esptool.py on PATH
    for exe in ("esptool", "esptool.py"):
        found = shutil.which(exe)
        if found:
            candidates.append([found])

    # 4. Current sys.executable + tool-esptoolpy/esptool.py
    if pio_esptool.is_file():
        candidates.append([sys.executable, str(pio_esptool)])

    # 5. Current sys.executable -m esptool
    candidates.append([sys.executable, "-m", "esptool"])

    for cand in candidates:
        if _probe_esptool(cand):
            return cand

    raise FileNotFoundError(
        "Could not find a working esptool (probed PlatformIO penv, PATH, tool-esptoolpy, and python -m esptool)"
    )


def detect_merge_subcommand(esptool_cmd: list[str]) -> str:
    """Detect whether esptool expects 'merge-bin' (v5+) or 'merge_bin' (v4)."""
    res = subprocess.run(
        [*esptool_cmd, "--help"],
        capture_output=True,
        text=True,
        check=False,
    )
    help_text = (res.stdout or "") + "\n" + (res.stderr or "")
    if "merge-bin" in help_text:
        return "merge-bin"
    if "merge_bin" in help_text:
        return "merge_bin"
    return "merge-bin"


def build_esptool_command(
    esptool_cmd: list[str],
    subcommand: str,
    output_path: Path | str,
    bootloader_path: Path | str,
    partitions_path: Path | str,
    boot_app0_path: Path | str,
    firmware_path: Path | str,
) -> list[str]:
    """Build the esptool command list for ESP32-S3 factory image merging."""
    if subcommand not in ("merge-bin", "merge_bin"):
        raise ValueError(f"Unsupported merge subcommand: {subcommand}")

    if subcommand == "merge-bin":
        flash_mode_flag = "--flash-mode"
        flash_freq_flag = "--flash-freq"
        flash_size_flag = "--flash-size"
    else:
        flash_mode_flag = "--flash_mode"
        flash_freq_flag = "--flash_freq"
        flash_size_flag = "--flash_size"

    return [
        *esptool_cmd,
        "--chip",
        "esp32s3",
        subcommand,
        "-o",
        str(output_path),
        flash_mode_flag,
        "dio",
        flash_freq_flag,
        "80m",
        flash_size_flag,
        "4MB",
        OFFSET_BOOTLOADER,
        str(bootloader_path),
        OFFSET_PARTITIONS,
        str(partitions_path),
        OFFSET_BOOT_APP0,
        str(boot_app0_path),
        OFFSET_FIRMWARE,
        str(firmware_path),
    ]


def find_boot_app0(build_dir: Path) -> Path:
    """Locate boot_app0.bin in build_dir or PlatformIO framework packages."""
    local = build_dir / "boot_app0.bin"
    if local.is_file():
        return local

    pio_core = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    pio_packages = Path(os.environ.get("PLATFORMIO_PACKAGES_DIR", pio_core / "packages"))
    matches = sorted(
        glob.glob(str(pio_packages / "framework-arduinoespressif32*" / "tools" / "partitions" / "boot_app0.bin"))
    )
    if matches:
        return Path(matches[0])

    raise FileNotFoundError(
        f"Could not find boot_app0.bin in {build_dir} or {pio_packages}"
    )


def merge_factory_bin(
    build_dir: Path,
    output_path: Path,
    bootloader_path: Path | None = None,
    partitions_path: Path | None = None,
    boot_app0_path: Path | None = None,
    firmware_path: Path | None = None,
) -> Path:
    bootloader = bootloader_path or (build_dir / "bootloader.bin")
    partitions = partitions_path or (build_dir / "partitions.bin")
    boot_app0 = boot_app0_path or find_boot_app0(build_dir)
    firmware = firmware_path or (build_dir / "firmware.bin")

    for label, p in (
        ("bootloader.bin", bootloader),
        ("partitions.bin", partitions),
        ("boot_app0.bin", boot_app0),
        ("firmware.bin", firmware),
    ):
        if not p.is_file():
            raise FileNotFoundError(f"Missing {label}: {p}")

    esptool_cmd = find_esptool()
    subcommand = detect_merge_subcommand(esptool_cmd)
    cmd = build_esptool_command(
        esptool_cmd=esptool_cmd,
        subcommand=subcommand,
        output_path=output_path,
        bootloader_path=bootloader,
        partitions_path=partitions,
        boot_app0_path=boot_app0,
        firmware_path=firmware,
    )

    output_path.parent.mkdir(parents=True, exist_ok=True)
    res = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if res.returncode != 0:
        fallback_sub = "merge_bin" if subcommand == "merge-bin" else "merge-bin"
        fallback_cmd = build_esptool_command(
            esptool_cmd=esptool_cmd,
            subcommand=fallback_sub,
            output_path=output_path,
            bootloader_path=bootloader,
            partitions_path=partitions,
            boot_app0_path=boot_app0,
            firmware_path=firmware,
        )
        res_fb = subprocess.run(fallback_cmd, capture_output=True, text=True, check=False)
        if res_fb.returncode != 0:
            primary_out = (res.stderr or res.stdout or "").strip()
            fallback_out = (res_fb.stderr or res_fb.stdout or "").strip()
            raise RuntimeError(
                f"esptool merge failed.\n"
                f"Primary ({subcommand}, rc={res.returncode}): {primary_out}\n"
                f"Fallback ({fallback_sub}, rc={res_fb.returncode}): {fallback_out}"
            )

    validate_factory_image(output_path)
    return output_path


def main(argv: list[str] | None = None) -> int:
    repo_root = Path(__file__).resolve().parent.parent
    default_build_dir = repo_root / ".pio" / "build" / "esp32-s3-zero"

    parser = argparse.ArgumentParser(description="Merge and validate ESP32-S3 factory flash image")
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=default_build_dir,
        help="PlatformIO build directory (default: .pio/build/esp32-s3-zero)",
    )
    parser.add_argument(
        "-o",
        "--output",
        type=Path,
        default=None,
        help="Output merged binary path (default: <build-dir>/esp32-web-bt-hid-factory.bin)",
    )
    parser.add_argument("--bootloader", type=Path, default=None)
    parser.add_argument("--partitions", type=Path, default=None)
    parser.add_argument("--boot-app0", type=Path, default=None)
    parser.add_argument("--firmware", type=Path, default=None)
    parser.add_argument(
        "--validate-only",
        type=Path,
        default=None,
        help="Only validate an existing merged binary without invoking esptool",
    )
    args = parser.parse_args(argv)

    if args.validate_only is not None:
        validate_factory_image(args.validate_only)
        print(f"Validated factory image: {args.validate_only} ({args.validate_only.stat().st_size} bytes)")
        return 0

    output_path = args.output or (args.build_dir / "esp32-web-bt-hid-factory.bin")
    merged = merge_factory_bin(
        build_dir=args.build_dir,
        output_path=output_path,
        bootloader_path=args.bootloader,
        partitions_path=args.partitions,
        boot_app0_path=args.boot_app0,
        firmware_path=args.firmware,
    )
    print(f"Created and validated factory image: {merged} ({merged.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
