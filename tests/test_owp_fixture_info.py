#!/usr/bin/env python3
"""Validate the OWP fixture INFO frame."""

from __future__ import annotations

import argparse
import json
import subprocess
import tempfile
import uuid
from pathlib import Path


EXPECTED_SYSTEM_UUID = "123e4567-e89b-12d3-a456-426614174000"
EXPECTED_SERVICE_UUID = "550e8400-e29b-41d4-a716-446655440000"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--fixture", required=True)
    args = parser.parse_args()

    completed = subprocess.run(
        [args.fixture, "--print-info"],
        text=True,
        capture_output=True,
        check=True,
    )
    frame = completed.stdout.strip()
    if not frame.startswith("INFO "):
        raise AssertionError(f"expected INFO frame, got {frame!r}")

    payload = json.loads(frame.removeprefix("INFO "))
    assert payload["version"] == "1.0"
    assert payload["server_id"] == "sleet-server-1"
    assert payload["system_label"] == "Example OMS Platform"
    assert payload["uuids"]["system"] == EXPECTED_SYSTEM_UUID
    assert payload["uuids"]["service"] == EXPECTED_SERVICE_UUID

    # The values must parse as RFC 4122 UUIDs, matching the C2 client's INFO
    # payload expectations.
    uuid.UUID(payload["uuids"]["system"])
    uuid.UUID(payload["uuids"]["service"])

    with tempfile.TemporaryDirectory() as temp_dir:
        invalid = subprocess.run(
            [
                args.fixture,
                "--listen",
                "127.0.0.1:999999999999999999999",
                "--capture",
                str(Path(temp_dir) / "owp.jsonl"),
            ],
            text=True,
            capture_output=True,
            check=False,
        )
    if invalid.returncode == 0:
        raise AssertionError("overlong listen port should be rejected")
    if "listen port must be in 1..65535" not in invalid.stderr:
        raise AssertionError(f"unexpected invalid port error: {invalid.stderr!r}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
