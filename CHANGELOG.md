# Changelog

All notable changes to Hello World Starter Kit (HWSK) `skills/rf-fm-demod` will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Calendar Versioning](https://calver.org/) (`vYYYY.MM.NN`).

## [v2026.11.01](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.11.01) ([diff](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.10.02...v2026.11.01))

### Added

- Operational HTTP `/health`, `/ready`, and `/status` listener (default port `21327`) with `--health-check` CLI self-probe and container healthchecks.
- `restart: unless-stopped` policy in `compose.yaml`.
- Project icon asset (`docs/rf-fm-demod-icon.png`).

### Changed

- Upgraded container base images to AlmaLinux 10.2 and updated the `vcpkg` baseline to `2026.07.29`.
- Made `Containerfile` self-contained by fetching pinned Agile Mission Suite (AMS) interface, library, and Squall Radio Frequency (RF) Multi-Function Aperture (MFA) Encapsulation Layer (MEL) dependencies internally during container builds.
- Reduced In-phase/Quadrature (I/Q) hot-loop overhead by eliminating temporary decimator buffer copies and deferring timestamp formatting and audio power calculation until needed.
- Demoted per-publication `SignalReport` logs from `INFO` to `DEBUG` and added a periodic 60-second `INFO` publication summary.
- Defaulted health (`RF_FM_SKILL_HEALTH_ADDRESS`) and audio TCP (`RF_FM_SKILL_AUDIO_TCP_ADDRESS`) bind addresses to `127.0.0.1` (`0.0.0.0` in `Containerfile`).

### Fixed

- Added `SIGTERM` and `SIGINT` signal handling with cooperative queue, WebSocket, and worker-thread wakeups so container and bare-metal instances exit cleanly.
- Hardened Open Mission Systems (OMS) WebSocket Protocol (OWP) frame parsing and VITA 49.2 demodulation against malformed inputs.

## [v2026.10.02](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.10.02) ([diff](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.10.01...v2026.10.02))

### Added

- Standardized contributor guide (`CONTRIBUTING.md`).

### Changed

- Migrated integration smoke validation to `la-cal-mock-server` from `test/la-cal-harness`.
- Lowered default `energy_threshold` to `0.001` for pre-discriminator I/Q power detection.
- Pinned upstream interface, library, harness, and Squall RF MEL references to `v2026.10.02`.

### Removed

- In-tree `rf-fm-demod-owp-fixture` OWP mock server in favor of `test/la-cal-harness`.

### Fixed

- Gated Universal Command and Control Interface (UCI) `SignalReport` publication on pre-discriminator I/Q power and squelched demodulated audio below threshold to suppress phase-discriminator hiss.
- Incorporated a per-run nonce and timestamp into `SignalReport` and `Signal` UUIDv5 derivation so identifiers remain unique across retries and restarts.

## [v2026.10.01](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.10.01) ([diff](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.09.01...v2026.10.01))

### Added

- UCI `PositionReport` validation for ISO-8601 UTC timestamps, geodetic coordinate bounds, and supported `AltitudeReference` values.
- Unified HWSK `Makefile` workflow, devcontainer configuration, and formatting checks.
- Federal licensing intent notice (`INTENT.md`) packaged into release archives.

### Changed

- Adopted shared CI pipelines and multi-stage `vcpkg` dependency caching in `Containerfile`.
- Excluded the test fixture binary from the runtime container image.

### Fixed

- Prevented periodic `ServiceStatus` heartbeats from reporting `NORMAL` after a worker failure.
- Fixed RF MEL receive callback lifecycle synchronization during teardown.
- Preserved a monotonic `SignalReport` counter across runtime retry loops.
- Included `compose.dev.yaml`, `INTENT.md`, and third-party license reports in release bundles.

## [v2026.09.01](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.09.01) ([diff](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.06.01...v2026.09.01))

### Added

- Multi-architecture (`linux/amd64` and `linux/arm64`) container builds, CycloneDX Software Bill of Materials (SBOM) generation, and per-architecture runtime and developer kit release archives.
- Standalone native `rf-fm-demod` release binaries.

### Changed

- Updated Squall RF MEL package resolution to use architecture-specific, namespace-relative defaults.

## [v2026.06.01](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.06.01)

### Added

- Initial release.

---

## Releases

- **[v2026.11.01](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.11.01)** ([diff](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.10.02...v2026.11.01))
- **[v2026.10.02](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.10.02)** ([diff](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.10.01...v2026.10.02))
- **[v2026.10.01](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.10.01)** ([diff](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.09.01...v2026.10.01))
- **[v2026.09.01](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.09.01)** ([diff](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.06.01...v2026.09.01))
- **[v2026.06.01](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.06.01)**

[v2026.11.01]: https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.10.02...v2026.11.01
[v2026.10.02]: https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.10.01...v2026.10.02
[v2026.10.01]: https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.09.01...v2026.10.01
[v2026.09.01]: https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/compare/v2026.06.01...v2026.09.01
[v2026.06.01]: https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod/-/releases/v2026.06.01
