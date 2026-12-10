# RF FM Demod

RF FM Demod is a C++ reference implementation for FM demodulation over IQ samples. Integrating against the AMS GRA RF MEL IDD, it receives `ComplexINT16` IQ frames through an AMS GRA RF MEL `ProductRxEndpoint`, runs a C++20 DSP core, streams raw PCM audio to a configured TCP port for `ffplay`, and publishes rate-limited UCI `SignalReport` messages over OWP.

## Prerequisites

- Podman and podman-compose for container runs and container-backed validation.
- A C++20 toolchain, Python 3, CMake, Ninja, vcpkg, Boost, nlohmann-json, and GoogleTest for direct host builds.
- `ffplay` for local raw PCM audio playback.
- AMS GRA RF MEL shared library staged as `vendor/libs/librf_mel.so` for MEL integration validation and image builds.
- Squall RF, Couloir, and LA-CAL Harness container images staged locally for `make integration-smoke` smoke validation.
- A reachable RF MEL Couloir control target for runtime operation.

The container targets install the C++ build dependencies in the builder image. Runtime deployments provide a MEL provider (such as Squall, which serves as the first integration used for the demo, though the skill operates independently of any specific integration via the MEL IDD) `librf_mel.so` at the path named by the RF MEL registry. The runtime passes the configured opaque `config` path from the registry to the RF MEL factory. RF FM Demod receives IQ samples through the RF MEL `ComplexINT16` callback path; direct UDP IQ ingest is unsupported.

## Installation

```bash
git clone https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod.git
cd rf-fm-demod
```

### AMS GRA RF MEL Dependency

To run with the default registry, place the MEL provider `librf_mel.so` dynamic library at the configured library path. Runtime image packaging and MEL integration validation require the same file under `vendor/libs/`; the runtime image installs it at `/usr/lib64/librf_mel.so`.

```bash
mkdir -p vendor/libs
cp /path/to/mel-provider/latest/librf_mel.so vendor/libs/librf_mel.so
make validate-rf-mel
```

### Validation assets

`make gate-fast` and `make gate` run source-mounted build/test checks without requiring implementation-specific artifacts. `make integration-smoke` additionally validates the staged AMS GRA RF MEL shared library (e.g., MEL provider) and runs the compose-backed integration smoke test, so the Squall RF and Couloir images (matching the configured `SQUALL_MEL_VERSION`) and the LA-CAL Harness image (`LA_CAL_HARNESS_IMAGE`) must already exist in the local container image store. Local validation does not download package files or pull container images.

CI resolves Squall under `${HELLO_WORLD_SK_NAMESPACE}/sensors/squall` by default. Each native builder-image build downloads `libsquall_rf_mel-${SQUALL_MEL_VERSION}-el10-${ARCH}.so` from that project's generic package registry into `vendor/libs/librf_mel.so`. Runtime builds require Squall RF and Couloir images from `${CI_REGISTRY}` under the same project path, using the same `SQUALL_MEL_VERSION` tag for both amd64 and arm64. See [CI variables](docs/configuration.md#ci-variables) for project, registry, and image overrides.

CI runs a runtime image packaging smoke check and publishes generated API docs as job artifacts, but it does not launch the compose-backed smoke stack.

## Quick Start

### Container

```bash
# Set environment overrides
cp env.example .env

# Run the published image
podman-compose up

# Local source build
make compose-build-up
```

The runtime image includes a default config at `/etc/rf-fm-demod/config.json` and runs it by default. Override the config by passing another path to the image entrypoint:

```bash
podman run --rm -v "$PWD/config/default.json:/config.json:ro" \
  registry.gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod:latest \
  --config /config.json
```

### Runtime audio playback and reporting

Create a config file:

```json
{
  "rf_mel_registry_path": "/etc/rf-fm-demod/rf_mel_registry.json",
  "rf_mel_id": 1,
  "iq_sample_rate_hz": 1152000,
  "audio_sample_rate_hz": 32000,
  "audio_output_tcp_port": 21602,
  "owp_uri": "ws://127.0.0.1:21402",
  "owp_service_id": "rf-fm-demod",
  "owp_schema_version": "002.5.0",
  "owp_versions": ["1.0"],
  "virtual_aperture_definition_id": 0,
  "capability_ids": [],
  "position_subscription_id": "pos1",
  "position_topic": "mission.position-report",
  "signal_topic": "mission.signal-report",
  "service_status_topic": "mission.service-status",
  "energy_threshold": 0.001,
  "report_rate_limit_hz": 2.0,
  "service_status_rate_hz": 1.0,
  "center_frequency_hz": 106300000.0,
  "system_name": "supercell",
  "service_name": "supercell.service.rf-fm-demod",
  "mission_name": "mission",
  "namespace_uuid": "507e1ce1-1111-4444-8888-507e1ce11111"
}
```

For host audio playback, run `ffplay` to read from the TCP stream:

```bash
ffplay -fflags nobuffer -f s16le -ar 32000 -ch_layout mono tcp://127.0.0.1:21602
podman-compose up
```

The `ffplay -ar` value must match `audio_sample_rate_hz`. The RF backend (MFA) sample rate must match `iq_sample_rate_hz`, and the RF backend config feeding RF MEL must set `[format_conversion] target_format = "complex_int16"`. The configured OWP server must be reachable before RF MEL processing starts, and its service configuration must authorize the `owp_service_id` value from the config file.

## Supported Development Paths

This repository adopts the Unified Makefile Contract (`CONTAINER ?= 0`) and supports four development workflows:

### 1. Direct Host Execution (Default)
Run validation and builds directly on the host using the local C++20 / CMake toolchain:
```bash
make check       # Format check (clang-format) and CMake build check
make test        # Run unit and integration test suite via ctest
make gate-fast   # Fast iteration loop (check-fast + test-fast)
make gate        # Full validation gate (check + test + audit)
make build       # Compile rf-fm-demod binaries
```
*Note: Container builds fetch pinned AMS interface repositories and `libsquall_rf_mel.so` directly inside `Containerfile`; native host targets populate `vendor/` from `/build/vendor` or Git/package registry via `make ensure-interfaces` (set `SQUALL_MEL_PACKAGE_URL` to override the package download URL).*

### 2. Containerized Development (`CONTAINER=1`)
Wrap execution in a development container via Podman without installing local C++ or vcpkg tooling:
```bash
make build-builder-image  # Builds rf-fm-demod-dev:latest
export CONTAINER=1
make build                # Populates the rf-fm-demod-build (/workspace/build) volume
make gate-fast            # Executes check-fast and test-fast inside rf-fm-demod-dev container
make gate                 # Executes full validation gate inside container
```
*Note: `make compose-dev-up` (`compose.dev.yaml`) mounts `./vendor/libs/librf_mel.so` from the host and executes `/workspace/build/rf-fm-demod` from the `rf-fm-demod-build` (`BUILD_VOL`) volume. Stage `vendor/libs/librf_mel.so` (via `make ensure-interfaces` or manual copy) and populate the build volume with `CONTAINER=1 make build` before running `make compose-dev-up`.*

### 3. Container Image Assembly
Build the multi-stage container images locally:
```bash
make build-runtime-image    # Build minimal production runtime image (rf-fm-demod:latest)
make build-builder-image    # Build builder and dev images (rf-fm-demod-builder:latest, rf-fm-demod-dev:latest)
make image                  # Alias to build-runtime-image
```

### 4. Devcontainer Integration
Open in VS Code Dev Containers or any OCI-compliant devcontainer CLI (`.devcontainer/devcontainer.json` targets the `dev` stage in `Containerfile`).

## Architecture

```mermaid
flowchart TD
    MelProvider[librf_mel.so] -->|dlopen + createAdminMEL/createC2MEL/createDataMEL| Runtime[rf-fm-demod]
    MEL[AMS GRA RF MEL] -->|ProductRxEndpoint ComplexINT16| Runtime
    Runtime --> DSP[RF FM Demod DSP Core]
    DSP --> PCM[S16_LE Mono PCM]
    PCM -->|configured TCP port| ffplay[host ffplay]
    Runtime --> Detect[IQ Power Detection, Audio Squelch, and Rate Limit]
    OWP[UCI/OWP WebSocket Server] -->|PositionReport| C2[C2 Client Library]
    Detect -->|SignalReport| C2
    C2 -->|SignalReport| OWP
```

See [docs/architecture.md](docs/architecture.md) for current component details and [docs/contracts.md](docs/contracts.md) for external interface details.

## Features

- Runtime AMS GRA RF MEL receiver for `ComplexINT16` IQ frames
- JSON runtime configuration through `--config <path>`
- Raw S16_LE mono PCM output streamed to a configured TCP client for `ffplay`
- C++20 DSP library
- Stateful quadrature FM demodulation over `std::complex<float>` IQ samples
- Stateful average decimation for streaming audio output
- Pre-discriminator mean-square IQ power detection and audio squelch
- Rate-limited `SignalReport` publication for threshold-triggered detections
- UCI/OWP WebSocket client library for `PositionReport` subscription and `SignalReport` publication
- Minimal and RF-enriched UCI `SignalReport` JSON builders
- GoogleTest coverage for deterministic vectors, runtime config, RF MEL callback handling, audio conversion, a real signed 16-bit IQ capture, validated golden FM audio, and C2 protocol behavior
- Containerized CMake/vcpkg build
- Doxygen API documentation for public headers and runtime sources

## Configuration

The runtime requires `--config <path>` and reads RF MEL registry settings, sample-rate settings, audio output TCP port, C2 settings, detection settings, report rate limiting, UCI identity names, and logging controls from a JSON file and environment variables.

Release and devkit bundles include `compose.yaml`, `env.example`, `config/`, and `manifest.json`. Bundle names and their image archive filenames carry an `amd64` or `arm64` suffix. Each manifest records `arch` and the relative paths to its image archives; software bills of materials (SBOMs) describe the matching architecture's images.

See [docs/configuration.md](docs/configuration.md) for details.

## Documentation

- [docs/architecture.md](docs/architecture.md)
- [docs/configuration.md](docs/configuration.md)
- [docs/contracts.md](docs/contracts.md)
- [docs/decisions.md](docs/decisions.md)

Generate API documentation locally with `make host-docs` or `make dev-docs`; HTML output is written under `docs/api/`.

## Contributing

Contributions are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) for the local verification workflow, code style guidelines, and merge request requirements.

## License

This project is licensed under the Apache License 2.0. See [LICENSE](LICENSE) for details.
