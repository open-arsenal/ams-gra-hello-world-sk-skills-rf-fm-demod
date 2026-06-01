#!/usr/bin/env python3
"""Capture repeated RTL-SDR IQ recordings and convert CU8 to SC16LE.

This single script:
  1. probes the RTL-SDR,
  2. captures raw CU8 IQ with rtl_sdr,
  3. converts each capture to signed 16-bit little-endian IQ using numpy,
  4. removes the intermediate CU8 file,
  5. writes one sidecar JSON per capture, and
  6. writes a run manifest JSON.
"""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

import numpy as np


def utc_now() -> str:
    return dt.datetime.now(dt.UTC).strftime("%Y-%m-%dT%H:%M:%S.%fZ")


def stamp_now() -> str:
    return dt.datetime.now(dt.UTC).strftime("%Y%m%dT%H%M%SZ")


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def run_probe() -> dict[str, Any]:
    command = ["rtl_test", "-t"]
    try:
        proc = subprocess.run(
            command,
            text=True,
            capture_output=True,
            timeout=10,
            check=False,
        )
        return {
            "command": command,
            "timed_out": False,
            "return_code": proc.returncode,
            "stdout": proc.stdout,
            "stderr": proc.stderr,
        }
    except subprocess.TimeoutExpired as exc:
        return {
            "command": command,
            "timed_out": True,
            "return_code": None,
            "stdout": exc.stdout or "",
            "stderr": exc.stderr or "",
        }


def convert_cu8_to_sc16le(raw_cu8: Path, sc16le: Path) -> None:
    """Convert unsigned 8-bit offset-binary IQ to signed 16-bit LE IQ.

    Input and output are both interleaved IQIQIQ...
    Conversion is intentionally simple numpy:
        ((cu8.astype(np.int16) - 128) << 8).astype("<i2")
    """
    cu8 = np.fromfile(raw_cu8, dtype=np.uint8)
    sc16 = ((cu8.astype(np.int16) - 128) << 8).astype("<i2", copy=False)
    sc16.tofile(sc16le)


def require_command(name: str) -> None:
    if shutil.which(name) is None:
        raise SystemExit(f"Missing required command: {name}")


def write_json(path: Path, data: Any) -> None:
    path.write_text(json.dumps(data, indent=2) + "\n")


def display_path(path: Path, base_dir: Path) -> str:
    """Return a stable relative path for metadata when possible."""
    try:
        return path.resolve().relative_to(base_dir.resolve()).as_posix()
    except ValueError:
        return path.as_posix()


def print_plan(args: argparse.Namespace, complex_samples: int) -> None:
    expected_cu8_bytes = complex_samples * 2
    expected_sc16_bytes = complex_samples * 4
    print("RTL-SDR capture plan")
    print("--------------------")
    print(f"device index:              {args.device}")
    print(f"center frequency:          {args.frequency_hz} Hz")
    print(f"sample rate:               {args.sample_rate_sps} S/s")
    print(f"gain:                      {args.gain_db} dB")
    print(f"ppm correction:            {args.ppm_error}")
    print(f"capture duration:          {args.duration_seconds} seconds")
    print(f"complex samples/capture:   {complex_samples}")
    print(f"expected raw CU8 bytes:    {expected_cu8_bytes}")
    print(f"expected SC16 bytes:       {expected_sc16_bytes}")
    print(f"capture count:             {args.capture_count}")
    print(
        f"spacing:                   {args.interval_seconds} seconds between capture starts"
    )
    print(f"output directory:          {args.out_dir}")


def capture_one(
    *,
    args: argparse.Namespace,
    run_index: int,
    scheduled_start_monotonic: float,
    scheduled_start_utc: str,
    complex_samples: int,
    expected_cu8_bytes: int,
    expected_sc16_bytes: int,
    out_dir: Path,
    probe: dict[str, Any],
) -> dict[str, Any]:
    sleep_seconds = scheduled_start_monotonic - time.monotonic()
    if sleep_seconds > 0:
        print(
            f"Sleeping {sleep_seconds:.1f} seconds before "
            f"run {run_index}/{args.capture_count}...",
            flush=True,
        )
        time.sleep(sleep_seconds)

    start_stamp = stamp_now()
    base_name = (
        f"run_{run_index:03d}_{start_stamp}_"
        f"{args.frequency_hz}Hz_{args.sample_rate_sps}sps_"
        f"{args.duration_seconds:g}s_{args.gain_db:g}dB"
    )
    raw_cu8 = out_dir / f"{base_name}.cu8"
    sc16le = out_dir / f"{base_name}.sc16"
    sidecar = out_dir / f"{base_name}.json"

    rtl_sdr_command = [
        "rtl_sdr",
        "-d",
        str(args.device),
        "-f",
        str(args.frequency_hz),
        "-s",
        str(args.sample_rate_sps),
        "-g",
        str(args.gain_db),
        "-p",
        str(args.ppm_error),
        "-n",
        str(complex_samples),
        str(raw_cu8),
    ]

    print(f"Starting run {run_index}/{args.capture_count} at {utc_now()}", flush=True)
    capture_start_utc = utc_now()
    capture_start_monotonic = time.monotonic()
    proc = subprocess.run(rtl_sdr_command, text=True, capture_output=True, check=False)
    capture_end_monotonic = time.monotonic()
    capture_end_utc = utc_now()

    conversion_start_utc = utc_now()
    conversion_error = None
    if raw_cu8.exists():
        try:
            convert_cu8_to_sc16le(raw_cu8, sc16le)
        except Exception as exc:  # noqa: BLE001 - record in metadata before failing.
            conversion_error = repr(exc)
    else:
        conversion_error = "raw CU8 file was not created"
    conversion_end_utc = utc_now()

    raw_size = raw_cu8.stat().st_size if raw_cu8.exists() else 0
    raw_sha256 = sha256_file(raw_cu8) if raw_cu8.exists() else None
    sc16_size = sc16le.stat().st_size if sc16le.exists() else 0
    sc16_sha256 = sha256_file(sc16le) if sc16le.exists() else None
    if raw_cu8.exists():
        raw_cu8.unlink()

    metadata_command = [*rtl_sdr_command]
    metadata_command[-1] = display_path(raw_cu8, Path.cwd())

    metadata: dict[str, Any] = {
        "run_index": run_index,
        "scheduled_start_utc": scheduled_start_utc,
        "capture_start_utc": capture_start_utc,
        "capture_end_utc": capture_end_utc,
        "capture_elapsed_seconds": capture_end_monotonic - capture_start_monotonic,
        "conversion_start_utc": conversion_start_utc,
        "conversion_end_utc": conversion_end_utc,
        "conversion_error": conversion_error,
        "device_index": args.device,
        "center_frequency_hz": args.frequency_hz,
        "center_frequency_mhz": args.frequency_hz / 1_000_000,
        "sample_rate_sps": args.sample_rate_sps,
        "gain_db": args.gain_db,
        "ppm_error": args.ppm_error,
        "duration_seconds_requested": args.duration_seconds,
        "complex_samples_requested": complex_samples,
        "capture_count_planned": args.capture_count,
        "interval_seconds_between_capture_starts": args.interval_seconds,
        "rtl_sdr_command": metadata_command,
        "rtl_sdr_return_code": proc.returncode,
        "rtl_sdr_stdout": proc.stdout,
        "rtl_sdr_stderr": proc.stderr,
        "rtl_test_probe": probe,
        "conversion_source": {
            "format": "RTL-SDR CU8: unsigned 8-bit offset-binary interleaved IQ, IQIQIQ...",
            "bytes_expected": expected_cu8_bytes,
            "bytes_actual": raw_size,
            "sha256": raw_sha256,
            "retained": False,
        },
        "sc16": {
            "path": display_path(sc16le, Path.cwd()),
            "format": "signed 16-bit little-endian interleaved IQ, IQIQIQ...",
            "conversion_formula": "numpy: ((cu8.astype(np.int16) - 128) << 8).astype('<i2')",
            "bytes_expected": expected_sc16_bytes,
            "bytes_actual": sc16_size,
            "sha256": sc16_sha256,
        },
    }
    write_json(sidecar, metadata)

    print(
        json.dumps(
            {
                "run_index": run_index,
                "sidecar": display_path(sidecar, Path.cwd()),
                "sc16": display_path(sc16le, Path.cwd()),
                "rtl_sdr_return_code": proc.returncode,
            }
        ),
        flush=True,
    )

    if proc.returncode != 0:
        raise RuntimeError(f"rtl_sdr failed for run {run_index}; see sidecar metadata")
    if conversion_error is not None:
        raise RuntimeError(
            f"SC16 conversion failed for run {run_index}: {conversion_error}"
        )

    return metadata


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Capture repeated RTL-SDR IQ recordings as retained SC16LE files."
    )
    parser.add_argument("--device", type=int, default=0)
    parser.add_argument("--frequency-hz", type=int, default=106_300_000)
    parser.add_argument("--sample-rate-sps", type=int, default=1_152_000)
    parser.add_argument("--gain-db", type=float, default=49.6)
    parser.add_argument(
        "--duration",
        "--duration-seconds",
        dest="duration_seconds",
        type=float,
        default=3.0,
        help="capture duration in seconds per run",
    )
    parser.add_argument("--capture-count", type=int, default=5)
    parser.add_argument("--interval-seconds", type=float, default=300.0)
    parser.add_argument("--ppm-error", type=int, default=0)
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=None,
        help="output directory; defaults to ./YYYYMMDD using the UTC date",
    )
    parser.add_argument(
        "-y",
        "--yes",
        action="store_true",
        help="start without interactive confirmation",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    require_command("rtl_sdr")
    require_command("rtl_test")

    if args.out_dir is None:
        args.out_dir = Path(dt.datetime.now(dt.UTC).strftime("%Y%m%d"))

    out_dir = args.out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    complex_samples = round(args.sample_rate_sps * args.duration_seconds)
    expected_cu8_bytes = complex_samples * 2
    expected_sc16_bytes = complex_samples * 4

    print_plan(args, complex_samples)
    if not args.yes:
        answer = input("\nType YES to start captures: ")
        if answer != "YES":
            print("Aborted; no capture started.")
            return 0

    probe = run_probe()
    probe_file = out_dir / f"rtl_test_probe_{stamp_now()}.json"
    write_json(probe_file, probe)

    manifest_path = out_dir / f"manifest_{stamp_now()}.json"
    manifest: dict[str, Any] = {
        "created_utc": utc_now(),
        "plan": {
            "device_index": args.device,
            "center_frequency_hz": args.frequency_hz,
            "center_frequency_mhz": args.frequency_hz / 1_000_000,
            "sample_rate_sps": args.sample_rate_sps,
            "gain_db": args.gain_db,
            "ppm_error": args.ppm_error,
            "duration_seconds": args.duration_seconds,
            "complex_samples_per_capture": complex_samples,
            "expected_cu8_bytes_per_capture": expected_cu8_bytes,
            "expected_sc16_bytes_per_capture": expected_sc16_bytes,
            "capture_count": args.capture_count,
            "interval_seconds_between_capture_starts": args.interval_seconds,
        },
        "rtl_test_probe_file": display_path(probe_file, Path.cwd()),
        "rtl_test_probe": probe,
        "runs": [],
    }
    write_json(manifest_path, manifest)

    first_start_monotonic = time.monotonic()
    first_start_datetime = dt.datetime.now(dt.UTC)

    try:
        for run_index in range(1, args.capture_count + 1):
            scheduled_start_monotonic = (
                first_start_monotonic + (run_index - 1) * args.interval_seconds
            )
            scheduled_start_dt = first_start_datetime + dt.timedelta(
                seconds=(run_index - 1) * args.interval_seconds
            )
            scheduled_start_utc = scheduled_start_dt.strftime("%Y-%m-%dT%H:%M:%S.%fZ")

            run_metadata = capture_one(
                args=args,
                run_index=run_index,
                scheduled_start_monotonic=scheduled_start_monotonic,
                scheduled_start_utc=scheduled_start_utc,
                complex_samples=complex_samples,
                expected_cu8_bytes=expected_cu8_bytes,
                expected_sc16_bytes=expected_sc16_bytes,
                out_dir=out_dir,
                probe=probe,
            )
            manifest["runs"].append(run_metadata)
            write_json(manifest_path, manifest)
    except KeyboardInterrupt:
        manifest["interrupted_utc"] = utc_now()
        write_json(manifest_path, manifest)
        print("Interrupted; manifest updated.", file=sys.stderr)
        return 130

    manifest["completed_utc"] = utc_now()
    write_json(manifest_path, manifest)
    print(f"All captures complete. Manifest: {display_path(manifest_path, Path.cwd())}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
