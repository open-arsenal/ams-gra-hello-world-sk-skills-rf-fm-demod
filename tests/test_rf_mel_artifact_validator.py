#!/usr/bin/env python3
"""Behavior tests for the RF MEL artifact validator."""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


class ArtifactValidatorTest(unittest.TestCase):
    def setUp(self) -> None:
        self.work_dir = Path(self.args.work_dir)
        self.work_dir.mkdir(parents=True, exist_ok=True)

    def run_validator(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(self.args.validator), *args],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )

    def test_accepts_valid_exported_library(self) -> None:
        result = self.run_validator("--path", str(self.args.valid_library))

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Validated RF MEL library", result.stdout)

    def test_rejects_missing_library_with_prestage_instructions(self) -> None:
        missing_path = self.work_dir / "missing-librf_mel.so"

        result = self.run_validator("--path", str(missing_path))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("missing RF MEL library", result.stderr)
        self.assertIn("vendor/libs/librf_mel.so", result.stderr)

    def test_rejects_empty_library(self) -> None:
        with tempfile.NamedTemporaryFile(dir=self.work_dir, suffix=".so") as empty:
            result = self.run_validator("--path", empty.name)

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("empty RF MEL library", result.stderr)

    def test_rejects_non_elf_library(self) -> None:
        non_elf = self.work_dir / "not-an-elf.so"
        non_elf.write_text("not an ELF shared object", encoding="utf-8")

        result = self.run_validator("--path", str(non_elf))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not a valid ELF shared library", result.stderr)

    def test_rejects_wrong_architecture(self) -> None:
        result = self.run_validator(
            "--path",
            str(self.args.valid_library),
            "--expected-machine",
            "Definitely Wrong Architecture",
        )

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("architecture mismatch", result.stderr)

    def test_rejects_missing_required_exports(self) -> None:
        result = self.run_validator("--path", str(self.args.missing_exports_library))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("missing required RF MEL exports", result.stderr)
        self.assertIn("createAdminMEL", result.stderr)
        self.assertIn("createC2MEL", result.stderr)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--validator", type=Path, required=True)
    parser.add_argument("--valid-library", type=Path, required=True)
    parser.add_argument("--missing-exports-library", type=Path, required=True)
    parser.add_argument("--work-dir", type=Path, required=True)
    return parser.parse_args()


if __name__ == "__main__":
    ArtifactValidatorTest.args = parse_args()
    unittest.main(argv=[sys.argv[0]])
