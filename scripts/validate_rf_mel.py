#!/usr/bin/env python3
"""Validate the staged RF MEL shared library."""

from __future__ import annotations

import argparse
import os
import platform
import subprocess
import sys
from pathlib import Path

DEFAULT_LIBRARY = Path("vendor/libs/librf_mel.so")
REQUIRED_EXPORTS = (
    "createAdminMEL",
    "createC2MEL",
    "createDataMEL",
)
MACHINE_BY_PLATFORM = {
    "aarch64": "AArch64",
    "arm64": "AArch64",
    "x86_64": "Advanced Micro Devices X86-64",
}


class ValidationError(Exception):
    """Raised when the RF MEL shared library is invalid."""


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Validate vendor/libs/librf_mel.so before builds run."
    )
    parser.add_argument(
        "--path",
        type=Path,
        default=DEFAULT_LIBRARY,
        help=f"Shared library path to validate (default: {DEFAULT_LIBRARY})",
    )
    parser.add_argument(
        "--expected-machine",
        default=os.environ.get("RF_FM_SKILL_RF_MEL_EXPECTED_MACHINE"),
        help="Expected ELF Machine field; defaults to the current platform.",
    )
    parser.add_argument(
        "--readelf",
        default="readelf",
        help="readelf executable to use for ELF inspection.",
    )
    return parser.parse_args()


def current_machine() -> str:
    machine = platform.machine().lower()
    try:
        return MACHINE_BY_PLATFORM[machine]
    except KeyError as error:
        raise ValidationError(
            "unsupported build architecture for RF MEL validation: "
            f"{platform.machine()}; set --expected-machine explicitly"
        ) from error


def run_readelf(readelf: str, *args: str, path: Path) -> str:
    try:
        result = subprocess.run(
            [readelf, *args, str(path)],
            check=True,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
    except FileNotFoundError as error:
        raise ValidationError(
            f"readelf executable not found: {readelf}; install binutils"
        ) from error
    except subprocess.CalledProcessError as error:
        detail = (error.stderr or error.stdout).strip()
        if detail:
            raise ValidationError(
                f"{path} is not a valid ELF shared library: {detail}"
            ) from error
        raise ValidationError(f"{path} is not a valid ELF shared library") from error
    return result.stdout


def value_after_colon(line: str) -> str | None:
    if ":" not in line:
        return None
    return line.split(":", 1)[1].strip()


def parse_header(header: str, path: Path) -> tuple[str, str]:
    elf_type = None
    machine = None
    for line in header.splitlines():
        stripped = line.strip()
        if stripped.startswith("Type:"):
            elf_type = value_after_colon(stripped)
        elif stripped.startswith("Machine:"):
            machine = value_after_colon(stripped)

    if elf_type is None:
        raise ValidationError(f"{path} ELF header is missing Type")
    if machine is None:
        raise ValidationError(f"{path} ELF header is missing Machine")
    return elf_type, machine


def parse_defined_dynamic_symbols(symbols: str) -> set[str]:
    names: set[str] = set()
    for line in symbols.splitlines():
        parts = line.split(maxsplit=7)
        if len(parts) < 8 or not parts[0].endswith(":"):
            continue
        ndx = parts[6]
        if ndx == "UND":
            continue
        name = parts[7].split("@", 1)[0]
        if name:
            names.add(name)
    return names


def validate(path: Path, expected_machine: str | None, readelf: str) -> None:
    if not path.exists():
        raise ValidationError(
            f"missing RF MEL library: {path}; pre-stage Squall "
            "as vendor/libs/librf_mel.so"
        )
    if not path.is_file():
        raise ValidationError(f"RF MEL path is not a file: {path}")
    if path.stat().st_size == 0:
        raise ValidationError(
            f"empty RF MEL library: {path}; replace it with the real "
            "Squall librf_mel.so"
        )

    expected = expected_machine or current_machine()
    header = run_readelf(readelf, "--file-header", path=path)
    elf_type, machine = parse_header(header, path)

    if not elf_type.startswith("DYN"):
        raise ValidationError(
            f"{path} is ELF type {elf_type}, expected DYN shared-object format"
        )
    if machine != expected:
        raise ValidationError(
            f"{path} architecture mismatch: ELF Machine is {machine}, "
            f"expected {expected}"
        )

    dyn_symbols = run_readelf(readelf, "--dyn-syms", "--wide", path=path)
    exported = parse_defined_dynamic_symbols(dyn_symbols)
    missing = [name for name in REQUIRED_EXPORTS if name not in exported]
    if missing:
        raise ValidationError(
            f"{path} is missing required RF MEL exports: "
            + ", ".join(missing)
        )


def main() -> int:
    args = parse_args()
    try:
        validate(args.path, args.expected_machine, args.readelf)
    except ValidationError as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1

    print(f"Validated RF MEL library: {args.path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
