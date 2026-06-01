#!/usr/bin/env python3
"""Demodulate a recorded RTL-SDR IQ file to raw 48 kHz S16_LE mono audio.

Example:
    ./fm_demod_file.py ./run_001_*.sc16 | aplay -t raw -f S16_LE -r 48000 -c 1
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import numpy as np


def infer_format(path: Path) -> str:
    suffix = path.suffix.lower()
    if suffix == ".cu8":
        return "cu8"
    if suffix in {".sc16", ".sc16le"}:
        return "sc16"
    raise SystemExit(
        "Could not infer format from extension; use --format cu8 or --format sc16"
    )


def load_iq(path: Path, fmt: str) -> np.ndarray:
    if fmt == "cu8":
        raw = np.fromfile(path, dtype=np.uint8)
        if raw.size % 2:
            raw = raw[:-1]
        iq_u8 = raw.reshape((-1, 2))
        i = (iq_u8[:, 0].astype(np.float32) - 127.5) / 128.0
        q = (iq_u8[:, 1].astype(np.float32) - 127.5) / 128.0
        return i + 1j * q

    if fmt == "sc16":
        raw = np.fromfile(path, dtype="<i2")
        if raw.size % 2:
            raw = raw[:-1]
        iq_i16 = raw.reshape((-1, 2))
        i = iq_i16[:, 0].astype(np.float32) / 32768.0
        q = iq_i16[:, 1].astype(np.float32) / 32768.0
        return i + 1j * q

    raise SystemExit(f"Unsupported format: {fmt}")


def lowpass_fir(sample_rate: float, cutoff_hz: float, taps: int) -> np.ndarray:
    if taps % 2 == 0:
        taps += 1
    n = np.arange(taps, dtype=np.float64) - (taps - 1) / 2
    h = 2 * cutoff_hz / sample_rate * np.sinc(2 * cutoff_hz / sample_rate * n)
    h *= np.hamming(taps)
    h /= np.sum(h)
    return h.astype(np.float32)


def deemphasis_75us(audio: np.ndarray, audio_rate: float) -> np.ndarray:
    # Standard US FM broadcast de-emphasis. y[n] = y[n-1] + a * (x[n] - y[n-1])
    tau = 75e-6
    dt = 1.0 / audio_rate
    alpha = dt / (tau + dt)
    out = np.empty_like(audio, dtype=np.float32)
    y = np.float32(0.0)
    for idx, x in enumerate(audio.astype(np.float32, copy=False)):
        y = y + alpha * (x - y)
        out[idx] = y
    return out


def demod_wbfm(
    iq: np.ndarray,
    sample_rate: float,
    audio_rate: float,
    audio_cutoff_hz: float,
    taps: int,
    deemphasis: bool,
) -> np.ndarray:
    decimation = sample_rate / audio_rate
    if abs(decimation - round(decimation)) > 1e-9:
        raise SystemExit(
            f"sample-rate/audio-rate must be an integer decimation; got {sample_rate}/{audio_rate}"
        )
    decimation_i = int(round(decimation))

    # Quadrature FM discriminator. Result is mono FM multiplex baseband.
    fm = np.angle(iq[1:] * np.conj(iq[:-1])).astype(np.float32)

    # Low-pass to mono audio bandwidth before decimation. This removes stereo pilot/subcarrier too.
    fir = lowpass_fir(sample_rate, audio_cutoff_hz, taps)
    audio = np.convolve(fm, fir, mode="same")[::decimation_i].astype(np.float32)

    if deemphasis:
        audio = deemphasis_75us(audio, audio_rate)

    # Drop startup/filter transient and normalize.
    trim = min(len(audio) // 20, 2000)
    if trim > 0 and len(audio) > 2 * trim:
        audio = audio[trim:-trim]

    peak = float(np.percentile(np.abs(audio), 99.9)) if audio.size else 0.0
    if peak > 0:
        audio = np.clip(audio / peak * 0.8, -1.0, 1.0)
    return audio


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Demodulate WBFM IQ recording to raw S16_LE mono audio"
    )
    parser.add_argument("input", type=Path, help="input .cu8 or .sc16 IQ file")
    parser.add_argument("--format", choices=["cu8", "sc16"], default=None)
    parser.add_argument(
        "--sample-rate", type=float, default=1_152_000, help="IQ sample rate in S/s"
    )
    parser.add_argument(
        "--audio-rate", type=float, default=48_000, help="output audio rate in Hz"
    )
    parser.add_argument(
        "--audio-cutoff",
        type=float,
        default=16_000,
        help="mono audio low-pass cutoff in Hz",
    )
    parser.add_argument("--taps", type=int, default=241, help="FIR low-pass tap count")
    parser.add_argument(
        "--no-deemphasis", action="store_true", help="disable 75 us FM de-emphasis"
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=None,
        help="write raw S16_LE audio to file instead of stdout",
    )
    args = parser.parse_args()

    fmt = args.format or infer_format(args.input)
    iq = load_iq(args.input, fmt)
    audio = demod_wbfm(
        iq=iq,
        sample_rate=args.sample_rate,
        audio_rate=args.audio_rate,
        audio_cutoff_hz=args.audio_cutoff,
        taps=args.taps,
        deemphasis=not args.no_deemphasis,
    )
    audio_i16 = (audio * 32767.0).astype("<i2", copy=False)

    if args.output is None:
        sys.stdout.buffer.write(audio_i16.tobytes())
    else:
        audio_i16.tofile(args.output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
