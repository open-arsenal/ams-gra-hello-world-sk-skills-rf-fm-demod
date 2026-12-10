# Configuration

## Runtime executable

`rf-fm-demod` requires a JSON configuration file passed with `--config <path>`.

```bash
rf-fm-demod --config config.json
ffplay -fflags nobuffer -f s16le -ar 32000 -ch_layout mono tcp://127.0.0.1:21602
```

The runtime image includes a default config at `/etc/rf-fm-demod/config.json` and runs `rf-fm-demod --config /etc/rf-fm-demod/config.json` unless another command is supplied.

The executable streams raw signed 16-bit little-endian mono PCM to a connected TCP client. Diagnostics are written to standard error.

### JSON config file

| Key | Type | Required | Default | Description | Valid values | Example |
|---|---|---:|---|---|---|---|
| `rf_mel_registry_path` | string | yes | none | Path to the AMS GRA RF MEL registry file. | Valid JSON registry file containing an object entry for `rf_mel_id` | `"/etc/rf-fm-demod/rf_mel_registry.json"` |
| `rf_mel_id` | integer | yes | none | Integer ID of the RF MEL registry entry to load. | Integer matching a registry object key | `1` |
| `iq_sample_rate_hz` | integer | yes | none | Incoming IQ sample rate in samples per second. | Positive 32-bit integer and an integer multiple of `audio_sample_rate_hz` | `1152000` |
| `audio_sample_rate_hz` | integer | yes | none | Output PCM audio sample rate in samples per second. | Positive 32-bit integer that divides `iq_sample_rate_hz` exactly | `32000` |
| `audio_output_tcp_port` | integer | no | `0` | TCP port that streams raw S16_LE mono PCM audio bytes. Use `ffplay` on the host to consume the stream. Set to `0` or omit to disable output. | Port in `0..65535` | `21602` |
| `owp_uri` | string | yes | none | UCI/OWP WebSocket URI. `RF_FM_SKILL_OWP_URI` overrides the full value; `RF_FM_SKILL_OWP_PORT` overrides only the port. Hostnames are unsupported. | `ws://<ipv4>:<port>` or `ws://<ipv4>:<port>/<path>` with port in `1..65535` | `"ws://127.0.0.1:21402"` |
| `owp_service_id` | string | yes | none | OWP service identifier sent in `INIT`. | Letters, digits, `_`, `-`, or `.` | `"rf-fm-demod-skill"` |
| `owp_schema_version` | string | yes | none | UCI schema version sent in `INIT` and written into `SignalReport.MessageHeader.SchemaVersion`. | Non-empty string accepted by the OWP server | `"002.5.0"` |
| `owp_versions` | string array | yes | none | OWP protocol versions offered during `INIT`. | Non-empty array of non-empty strings | `["1.0"]` |
| `virtual_aperture_definition_id` | integer | yes | none | AMS GRA Virtual Aperture Definition ID requested from the C2 MEL. | Integer ID | `0` |
| `capability_ids` | string array | yes | none | AMS GRA capability IDs requested for the Virtual Aperture. | Array of valid UCI UUID string capabilities | `[]` |
| `position_subscription_id` | string | yes | none | Subscription identifier used for `PositionReport` messages. | Letters, digits, `_`, `-`, or `.` | `"pos1"` |
| `position_topic` | string | yes | none | OWP topic used for the `PositionReport` subscription. | Letters, digits, `_`, `-`, or `.` | `"mission.position-report"` |
| `signal_topic` | string | yes | none | OWP topic used for `SignalReport` publication. | Letters, digits, `_`, `-`, or `.` | `"mission.signal-report"` |
| `service_status_topic` | string | yes | none | OWP topic used for `ServiceStatus` publication. | Letters, digits, `_`, `-`, or `.` | `"mission.service-status"` |
| `energy_threshold` | number | yes | none | Mean-square normalized IQ power (`I² + Q²`) threshold required to unmute audio squelch and publish a signal report. | Positive finite number | `0.001` |
| `report_rate_limit_hz` | number | yes | none | Maximum number of `SignalReport` messages to publish per second. | Positive finite number | `2.0` |
| `service_status_rate_hz` | number | yes | none | Number of `ServiceStatus` messages published per second. | Positive finite number | `1.0` |
| `center_frequency_hz` | number | yes | none | RF center frequency reported for detections, in hertz. | Positive finite number | `106300000.0` |
| `system_name` | string | yes | none | System name used for UUIDv5 generation of `SystemID`. | Non-empty string | `"supercell"` |
| `service_name` | string | yes | none | Short service name used for UUIDv5 generation of `ServiceID` and the UCI `DescriptiveLabel`. | Non-empty string | `"rf-fm-demod"` |
| `mission_name` | string | yes | none | Mission name used for UUIDv5 generation of the `MissionID` included in `ServiceStatus` headers. Can be overridden by `RF_FM_SKILL_MISSION_NAME`. | Non-empty string | `"mission"` |
| `namespace_uuid` | string | yes | none | Namespace UUID used for UUIDv5 generation. Can be overridden by the `NAMESPACE_UUID` environment variable. | UCI UUID string | `"507e1ce1-1111-4444-8888-507e1ce11111"` |

Example:

```json
{
  "rf_mel_registry_path": "/etc/rf-fm-demod/rf_mel_registry.json",
  "rf_mel_id": 1,
  "iq_sample_rate_hz": 1152000,
  "audio_sample_rate_hz": 32000,
  "audio_output_tcp_port": 21602,
  "owp_uri": "ws://127.0.0.1:21402",
  "owp_service_id": "rf-fm-demod-skill",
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
  "service_name": "rf-fm-demod",
  "mission_name": "mission",
  "namespace_uuid": "507e1ce1-1111-4444-8888-507e1ce11111"
}
```

### CLI flags

| Flag | Required | Description |
|---|---:|---|
| `--config <path>` | yes | Path to the JSON configuration file. |

## Environment variables

| Variable | Type | Required | Default | Description | Valid values | Example |
|---|---|---:|---|---|---|---|
| `RF_FM_SKILL_OWP_URI` | string | no | `owp_uri` config value | Overrides the configured UCI/OWP WebSocket URI. | `ws://<ipv4>:<port>` or `ws://<ipv4>:<port>/<path>` | `"ws://127.0.0.1:21402"` |
| `RF_FM_SKILL_OWP_PORT` | integer | no | port from `owp_uri` | Overrides only the port portion of the effective OWP WebSocket URI. | TCP port in `1..65535` | `21402` |
| `RF_FM_SKILL_MISSION_NAME` | string | no | `mission_name` config value | Overrides the mission name used for deterministic UCI `MissionID` generation. | Non-empty string | `"mission"` |
| `RF_FM_SKILL_HEALTH_ADDRESS` | string | no | `127.0.0.1` (`0.0.0.0` in `Containerfile`) | IPv4 bind address for the operational HTTP health server. | IPv4 address | `"127.0.0.1"` |
| `RF_FM_SKILL_AUDIO_TCP_ADDRESS` | string | no | `127.0.0.1` (`0.0.0.0` in `Containerfile`) | IPv4 bind address for the optional audio PCM TCP listener (`audio_output_tcp_port`). | IPv4 address | `"127.0.0.1"` |
| `RF_FM_SKILL_LOG_LEVEL` | string | no | `info` | Runtime log level. `debug` adds periodic IQ and report diagnostics; `trace` is reserved for verbose runtime details. | `info`, `debug`, or `trace` | `"debug"` |
| `NAMESPACE_UUID` | string | no | `namespace_uuid` config value | Overrides the namespace UUID used for deterministic UCI UUID generation. | UCI UUID string | `"507e1ce1-1111-4444-8888-507e1ce11111"` |

## Precedence

Environment values override JSON configuration for the same runtime setting:

2. `RF_FM_SKILL_OWP_URI` overrides `owp_uri`; `RF_FM_SKILL_OWP_PORT` then overrides the effective URI port.
5. `RF_FM_SKILL_MISSION_NAME` overrides `mission_name`.
6. `NAMESPACE_UUID` overrides `namespace_uuid`.

## Audio output

Runtime audio output is raw S16_LE mono PCM streamed to a TCP client connected to `audio_output_tcp_port` at `audio_sample_rate_hz`. Run `ffplay` to consume the stream:

```bash
ffplay -fflags nobuffer -f s16le -ar 32000 -ch_layout mono tcp://127.0.0.1:21602
podman-compose up
```

The `-ar` value must match `audio_sample_rate_hz` in the config file. Audio samples are dropped when no client is connected so the skill can continue running normally.

## RF MEL shared library

MEL integration validation and runtime image packaging require an AMS GRA RF MEL ELF shared object at `vendor/libs/librf_mel.so`. Foundational source build and validation targets do not require MEL provider artifacts. Validate the staged file before running implementation-specific checks or image packaging:

```bash
make validate-rf-mel
```

The validator requires a non-empty ELF shared object for the current architecture with these exports: `createAdminMEL`, `createC2MEL`, and `createDataMEL`.

## RF MEL registry

The RF MEL registry is a JSON object keyed by RF MEL ID. Each entry contains the factory configuration string and dynamic library path:

```json
{
  "1": {
    "config": "/etc/rf-fm-demod/provider.json",
    "library": "/usr/lib64/librf_mel.so"
  }
}
```

The runtime selects the object whose key matches `rf_mel_id`, opens the `library` path with the dynamic loader, resolves `createAdminMEL`, `createC2MEL`, and `createDataMEL`, and passes the `config` value to the factories. Startup fails if the registry is missing, malformed, missing the selected entry, contains invalid entry fields, the library cannot be opened, any factory symbol cannot be resolved, any factory returns no MEL instance, or the C2MEL Virtual Aperture control path is unavailable. RF MEL rejection of the Virtual Aperture or Job Request stops the current runtime attempt and is retried.

## RF backend (MFA) settings for RF MEL

The RF backend (MFA) that feeds RF MEL must output `ComplexINT16` payloads. Add this section to the RF backend TOML config used by the backend:

```toml
[format_conversion]
target_format = "complex_int16"
```

The RF backend source sample rate must match `iq_sample_rate_hz` in the RF FM Demod JSON config. RF FM Demod uses `iq_sample_rate_hz / audio_sample_rate_hz` as its decimation factor and does not resample mismatched RF input. RF FM Demod transitions the RF MFA into a receive job through `C2MEL` `VirtualAperture` and `JobRequest` interfaces; deployments should not use backend diagnostic control paths for Skill integration.

## C2 client settings

The runtime constructs the C2 client from the JSON config file. Service ID, topics, schema version, and OWP versions are explicit configuration values. OWP identifiers must contain only letters, digits, `_`, `-`, or `.`.

The OWP server must be configured to authorize the `owp_service_id` value, requested schema version, and configured topics. For example, if `owp_service_id` is `"rf-fm-demod-skill"`, the server-side service configuration must use the same service identifier.

The runtime opens separate OWP WebSocket sessions for `PositionReport` subscription and `SignalReport` publication.

## Build variables

| Variable | Default | Description |
|---|---:|---|
| `BUILD_DIR` | `/build/build` in CI builder image; `build` otherwise | CMake build directory. |
| `SOURCE_DIR` | `/build` when `BUILD_DIR=/build/build`; `.` otherwise | CMake source directory. |
| `CMAKE_BUILD_TYPE` | `Release` when `BUILD_DIR=/build/build`; `Debug` otherwise | CMake build type. |
| `VCPKG_ROOT` | `/opt/vcpkg` | vcpkg installation used by CMake. |
| `CMAKE_TOOLCHAIN_FILE` | `$(VCPKG_ROOT)/scripts/buildsystems/vcpkg.cmake` | vcpkg CMake toolchain file. |
| `VCPKG_INSTALLED_DIR` | `/build/vcpkg_installed` when present or `CONTAINER=1`; `build/vcpkg_installed` otherwise | vcpkg installed package directory passed to CMake. |
| `VCPKG_MANIFEST_INSTALL` | `OFF` when `/build/vcpkg_installed` is present or `CONTAINER=1`; `ON` otherwise | Controls whether CMake runs `vcpkg install` during configuration. |
| `IMAGE_NAME` | `rf-fm-demod` | Container image base name. |
| `TAG` | `latest` | Runtime, builder, and dev image tag. |
| `BUILD_VOL` | `rf-fm-demod-build` | Podman volume mounted at `/workspace/build` when `CONTAINER=1`. |
| `VCPKG_DOWNLOADS_VOL` | `rf-fm-demod-vcpkg-downloads` | Podman volume mounted at `/opt/vcpkg/downloads` when `CONTAINER=1`. |
| `COMPOSE` | `podman-compose` | Compose command used by `make compose-up`, `make compose-build-up`, and `make compose-dev-up`. |
| `RF_FM_SKILL_RF_MEL_LIBRARY` | `vendor/libs/librf_mel.so` | Local AMS GRA RF MEL shared library (e.g., MEL provider) path validated by implementation-specific checks. Runtime image packaging requires the canonical build-context path. |
| `CI_SERVER_FQDN` | `gitlab.com` | GitLab server FQDN used to derive `CI_API_V4_URL` and dependency clone URLs. |
| `CI_REGISTRY` | `registry.gitlab.com` | Container registry host used to derive `SQUALL_MEL_REGISTRY`. |
| `CI_API_V4_URL` | `https://$(CI_SERVER_FQDN)/api/v4` | GitLab API base URL used to derive the integration package download URL. |
| `HELLO_WORLD_SK_NAMESPACE` | `open-arsenal/ams-gra/hello-world-sk` | Root HWSK namespace used to derive Squall registry, package project, and dependency clone paths. |
| `SQUALL_MEL_VERSION` | project default | Squall MEL package and image version used by local smoke validation and CI artifact staging. |
| `RF_MEL_INTERFACE_VERSION` | `v2026.11.01` | Git tag or branch cloned for `interfaces/rf-mel` when `vendor/ams-interfaces` is fetched from Git. |
| `COMMON_MEL_INTERFACE_VERSION` | `v2026.11.01` | Git tag or branch cloned for `interfaces/common-mel` when `vendor/ams-interfaces` is fetched from Git. |
| `AMS_MATH_VERSION` | `v2026.11.01` | Git tag or branch cloned for `libraries/ams-math` when `vendor/ams-interfaces` is fetched from Git. |
| `AMS_VITA_VERSION` | `v2026.11.01` | Git tag or branch cloned for `libraries/ams-vita` when `vendor/ams-interfaces` is fetched from Git. |
| `SQUALL_MEL_REGISTRY` | `$(CI_REGISTRY)/$(HELLO_WORLD_SK_NAMESPACE)/sensors/squall` | Registry namespace for released Squall images (Squall is used as the first integration for demo purposes, but the skill is independent). |
| `SQUALL_RF_IMAGE` | `$(SQUALL_MEL_REGISTRY)/rf:$(SQUALL_MEL_VERSION)` | Squall RF image used by the local compose-backed smoke test and CI image availability check. |
| `SQUALL_COULOIR_IMAGE` | `$(SQUALL_MEL_REGISTRY)/couloir:$(SQUALL_MEL_VERSION)` | Squall Couloir image used by the local compose-backed smoke test and CI image availability check. |
| `LA_CAL_HARNESS_IMAGE` | `$(CI_REGISTRY)/$(HELLO_WORLD_SK_NAMESPACE)/test/la-cal-harness:v2026.11.01` | Shared `la-cal-harness` image providing `la-cal-mock-server` for the local compose-backed smoke test. |

## API documentation

`make host-docs` and `make dev-docs` generate Doxygen HTML under `docs/api/`. The documentation input set is `include/`, `src/`, and `README.md`. CI runs `make host-docs` in the audit job and publishes `docs/api/` as an artifact.

## Local smoke validation

`make integration-smoke` builds the builder image (validating the staged AMS GRA RF MEL shared library) and then runs `tests/integration-smoke/run.py`. The smoke runner requires these pre-staged local assets:

- `vendor/libs/librf_mel.so`
- `$(RF_FM_SKILL_DEV_IMAGE)`, defaulting to the local RF FM Demod dev image tag
- the cached `$(BUILD_VOL)` build volume populated by `make dev-build`
- `$(SQUALL_RF_IMAGE)`
- `$(SQUALL_COULOIR_IMAGE)`
- `$(LA_CAL_HARNESS_IMAGE)`

The smoke runner does not pull images, download packages, or rebuild the runtime image. It starts a local OWP fixture, the Squall RF backend, Couloir, and the current RF FM Demod source build with host networking. The integration smoke config uses `[format_conversion] target_format = "complex_int16"` and a 32 kHz simulated tone that matches the RF FM Demod smoke config sample rate. Checked-in smoke configs provide fallback port values. `RF_FM_SKILL_*` and `SQUALL_*` environment variables override those fallback values in the smoke runner and runtime. The test passes after the OWP fixture captures at least one `ServiceStatus` and one `SignalReport` publication.

## CI variables

| Variable | Default | Description |
|---|---:|---|
| `SQUALL_MEL_VERSION` | project default | Squall MEL package and prerequisite image version. |
| `HELLO_WORLD_SK_NAMESPACE` | `open-arsenal/ams-gra/hello-world-sk` | Root HWSK namespace on the current GitLab server (`${HELLO_WORLD_SK_NAMESPACE}/sensors/squall`), used for package downloads and the default image registry prefix. |
| `SQUALL_MEL_PACKAGE_URL` | Computed from the resolved Squall project, version, and architecture | Download URL for the AMS GRA RF MEL shared library (e.g., MEL provider), constructed by the builder job. |
| `SQUALL_MEL_REGISTRY` | `${CI_REGISTRY}/<resolved Squall project path>` | Registry prefix for Squall prerequisite images. |
| `SQUALL_RF_IMAGE` | `${SQUALL_MEL_REGISTRY}/rf:${SQUALL_MEL_VERSION}` | Squall RF image pre-pulled by CI image builds. |
| `SQUALL_COULOIR_IMAGE` | `${SQUALL_MEL_REGISTRY}/couloir:${SQUALL_MEL_VERSION}` | Squall Couloir image pre-pulled by CI image builds. |

The job shell resolves the project-relative defaults. Non-empty `HELLO_WORLD_SK_NAMESPACE`, `SQUALL_MEL_REGISTRY`, `SQUALL_RF_IMAGE`, and `SQUALL_COULOIR_IMAGE` CI variables override their respective defaults. Explicit image references take precedence over references derived from the registry prefix.

CI does not launch the compose-backed smoke stack. It downloads and validates the AMS GRA RF MEL shared library (e.g., MEL provider) during builder-image creation, verifies the configured Squall RF and Couloir images are available during runtime image packaging, runs a packaging smoke check against the built runtime image, scans both runtime and builder images, and publishes generated API docs from the audit job.

## Release bundles

Runtime and devkit bundles include:

- `compose.yaml`
- `env.example`
- `ports.json`
- `config/`
- `manifest.json` with the same port allocation embedded under `ports`

The devkit bundle also includes `compose.build.yaml`, `compose.hitl.yaml`, and a source archive.

## Compose variables

The compose files launch the skill and mount `provider.json`. Values can be set in the shell or in a local `.env` file copied from `env.example`.

| Variable | Default | Description |
|---|---:|---|
| `RF_FM_SKILL_OWP_PORT` | `21402` | UCI/OWP WebSocket port. The environment value has priority when set. |
| `SQUALL_COULOIR_GRPC_PORT` | `21203` | Couloir TCP gRPC control proxy port used by RF MEL and smoke validation. |
| `SQUALL_RF_HEALTH_PORT` | `21313` | RF backend health endpoint port used by smoke validation. |
| `SQUALL_RF_METRICS_PORT` | `21314` | RF backend Prometheus metrics endpoint port used by smoke validation. |
| `SQUALL_COULOIR_METRICS_PORT` | `21318` | Couloir health, status, and Prometheus metrics endpoint port used by smoke validation. |

The default compose file runs the configured image with its baked-in config. `compose.build.yaml` builds the runtime image from local source, `compose.dev.yaml` runs the builder image with the source tree mounted, and `compose.hitl.yaml` overrides the container command to use the baked-in `hitl-95_3.json` config.
