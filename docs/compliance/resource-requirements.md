# Resource Requirements Document (RRD)

## 1. Scope
* **Unit Name**: RF FM Demod
* **MPU Type**: AMS GRA Service MPU (Skill)

This document details the computing resources required by the `rf-fm-demod` service to operate nominally within an AMS GRA Mission System.

## 2. Hardware Resource Requirements

| Resource | Minimum Requirement | Recommended | Notes |
|---|---|---|---|
| **CPU Cores** | 1 Core | 2 Cores | Threaded execution: main thread for C2 and DSP, callback thread from RF MEL, background threads for job intervals and C2 receive/status. |
| **Memory (RAM)** | < 100 MB | < 250 MB | Low memory footprint; memory is primarily used by the bounded thread-safe IQ queue connecting the RF MEL callback to the main processing thread. |
| **GPU / Accelerators** | None | None | FM demodulation and decimation algorithms run entirely on the CPU. |
| **Storage (Disk)** | < 100 MB | < 100 MB | Container image footprint. No persistent state is internally cached to disk at runtime. |

## 3. Network & Data Requirements

| Interface | Protocol / Type | Expected Bandwidth | Notes |
|---|---|---|---|
| **OMS OWP (C2)** | WebSocket / TCP | < 1 Mbps | Low-bandwidth telemetry, tracking updates (`SignalReport`), and `ServiceStatus`. |
| **RF MEL** | Provided by `librf_mel.so` | > 10 Mbps | High-bandwidth interface. Speed requirements depend directly on `iq_sample_rate_hz` and the backend provider implementation. For example, 1.152 MHz sample rate with 16-bit complex IQ requires ~36.8 Mbps of throughput. |
| **Audio Output** | Raw PCM (TCP) | ~0.5 Mbps | Configurable TCP stream output. A 32 kHz signed 16-bit mono stream writes ~512 kbps to a connected client. |

## 4. Operational Boundaries
The service expects the underlying container orchestrator or Digital Payload Processor (DPP) to provide a POSIX-compliant execution environment (or OCI container runtime) and network routing to the OWP server. The provided `librf_mel.so` AMS GRA RF MEL implementation must match the system architecture and be injected properly via `vendor/libs/librf_mel.so` or volume mounts. Audio consumption (e.g., via `ffplay` reading the TCP port) is assumed to match the configured `audio_sample_rate_hz`.
