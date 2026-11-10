# Decisions

## vcpkg pin

The container build pins vcpkg with `VCPKG_REF=56bb2411609227288b70117ead2c47585ba07713`, the vcpkg ref selected for 2026-04-26. Pinning the package manager source makes dependency resolution and container builds reproducible.

## DSP algorithm parity

Quadrature demodulation matches the Rust reference formula `atan2((current * conj(previous)).imag, (current * conj(previous)).real) / pi`. The first sample of a stream returns `0.0` when no previous sample exists, and later blocks use retained previous-sample state.

## Streaming decimation continuity

Runtime audio decimation is stateful. The streaming average decimator retains incomplete sample windows across input frames so RF MEL callback boundaries do not drop samples or introduce cumulative timing drift. The existing stateless exact-window decimator remains available for bounded vectors and tests that intentionally drop incomplete tails.

## Runtime configuration

The runtime executable uses a required JSON configuration file passed with `--config <path>`. The config contains RF MEL registry, sample-rate, C2, reporting, and identity settings. Required settings do not have built-in defaults; missing values fail startup so deployments do not silently inherit placeholder behavior.

## Runtime audio stream

The runtime writes raw signed 16-bit little-endian mono PCM to the configured `audio_output_tcp_port` for consumption by `ffplay` or another raw PCM TCP client. The stream is live; audio data is dropped when no client is connected to prevent memory pressure or startup blocking.

## Runtime logging

C++ executables use spdlog for process logs. `RF_FM_SKILL_LOG_LEVEL` accepts `info`, `debug`, or `trace` and defaults to `info`; empty or unsupported values are startup errors. The runtime reserves standard output for explicit protocol output in helper commands and writes logs to standard error.

## IQ fixture retention

The repository retains one signed 16-bit IQ capture and metadata for real-data smoke testing. Unsigned raw capture files are not retained because the DSP tests consume signed 16-bit interleaved IQ data.

## Golden audio regression

The checked-in signed 16-bit IQ capture is the source fixture for the real-data audio regression. The test suite regenerates 48 kHz signed 16-bit mono PCM from that fixture and compares it with manually validated golden audio using exact fixture fingerprinting plus tolerant generated-sample, RMS, and zero-crossing checks.

## UCI/OWP client boundaries

Service ID, position topic, signal topic, schema version, and OWP versions are explicit caller-supplied settings. The client library avoids deployment-specific defaults and fails fast on protocol or transport errors so runtime integration can stop the current runtime attempt and retry C2 loss from a clean connection.

The client uses separate OWP WebSocket sessions for subscription reads and publication writes. This keeps the Boost.Beast streams single-purpose while allowing the runtime to publish a signal report when the position subscription is blocked waiting for the next message.

## SignalReport construction

The client library provides a minimal UCI `SignalReport` builder that matches the required UCI message structure. It also provides an RF detection report builder that adds the configured center frequency to `Parametrics.Frequency.FrequencyAverage` and maps the latest `PositionReport` coordinates into `CollectorKinematics` when a position report is available.

## Detection reporting without initial position

The runtime publishes a threshold-triggered detection even when no `PositionReport` has been received yet. In that startup case, `CollectorKinematics` is omitted rather than fabricating position data or dropping the report.

## Runtime report rate limiting

The runtime applies report rate limiting after energy detection. The first detection is publishable immediately, and later detections must wait for the minimum interval derived from `report_rate_limit_hz`.

## Runtime image default config

The runtime image includes `/etc/rf-fm-demod/config.json` as its default configuration and sets the container command to run `rf-fm-demod --config /etc/rf-fm-demod/config.json`. Operators can override the command or mount a replacement config when deployment-specific OWP, RF MEL, or report settings differ.

## Thread-safe IQ queue design

The RF MEL receive integration uses a thread-safe queue. The `ProductRxEndpoint` callback is owned by the external RF MEL provider and receives a variant pointer to a data buffer with provider-defined lifetime. To decouple DSP logic and UCI publication from provider callback timing, the callback copies the data frame into a local bounded queue. The endpoint binding owns the callback and queue so queued state remains alive through endpoint teardown. The main application pipeline thread later pops and processes this data synchronously.

## RF MEL direct dynamic loading

The runtime reads the RF MEL JSON registry itself, loads the selected entry's dynamic library with `dlopen`, resolves the `createAdminMEL`, `createC2MEL`, and `createDataMEL` factory symbols with `dlsym`, and passes the registry `config` value into the factories. The executable does not link against AMS GRA RF MEL at build time and preserves the upstream artifact name `librf_mel.so`. The registry is JSON to match the sibling IR runtime's ID-keyed registry pattern and avoid fragile XML parsing.

## RF MEL provider artifact validation

Foundational source build and validation targets do not require a MEL provider release artifact. MEL-specific validation and runtime image packaging require the real AMS GRA RF MEL shared library at `vendor/libs/librf_mel.so`. The build no longer creates placeholder shared objects. Validation rejects missing, empty, non-ELF, wrong-architecture, or incorrectly exported libraries before MEL integration validation or runtime image packaging.

## AMS GRA RF MEL control and data format

The runtime relies entirely on the MEL registry `config` strings to provide a local configuration file path (e.g., `provider.json`) to the MEL implementation. The Skill does not parse or inject control address or data host variables for the provider, maintaining a strict boundary where the application knows only the AMS GRA MEL standard interface, not the backend integration details. RF FM Demod requests `VirtualAperture` through `C2MEL`, registers its receive callback via `DataMEL`, and requests `JobDataFormat::ComplexINT16` using a `JobRequest`. Rejection of the Virtual Aperture or Job Request stops the current runtime attempt and is retried because provider readiness can be transient. A background thread periodically feeds `JobInterval` sequences to `addJobIntervals` to maintain a continuous receive timeline without exceeding IDD duration limits. RF backend (MFA) configs that feed RF MEL must set `[format_conversion] target_format = "complex_int16"`. The RF backend (MFA) sample rate must match `iq_sample_rate_hz` because RF FM Demod's decimator uses the configured ratio and does not resample mismatched input.

## UCI UUID resolution and generation

The runtime generates UCI `MissionID`, `SystemID`, and `ServiceID` UUIDs deterministically using RFC 4122 Version 5 (Name-based, SHA-1). Base identifiers are derived from a platform namespace UUID and the mission/system/service names. `RF_FM_SKILL_MISSION_NAME` overrides the configured mission name for deployments that need a mission-specific `ServiceStatus` header. Dynamic message identifiers (e.g., `SignalReportID` and `SignalID`) use the `ServiceID` as the namespace and incorporate a per-run nonce, detection timestamp, and sequence counter so retries and restarts do not reuse identifiers. This strategy produces mathematically sound, compliant UUIDs that establish visible hierarchy in debug logs without requiring manual UUID string configuration or manipulation.

## ServiceStatus model identity

The runtime uses `service_name` as the descriptive label on `ServiceStatus.MessageData.ServiceID` and `ServiceStatus.MessageHeader.ServiceID`. UCI defines the label as a visible string, so it is configured separately from runtime UUID identity and OWP service identifiers. `mission_name` is resolved with the same namespace UUID strategy and emitted as `MessageHeader.MissionID` because deployments require mission-scoped status messages.

## Self-contained integration smoke validation

Squall RF validation is separate from foundational source validation. The MEL integration target runs a compose-backed smoke test with the current RF FM Demod source build, released Squall RF image, released Couloir image, and `la-cal-mock-server` from the configured `la-cal-harness` image. MEL integration validation requires these images and `vendor/libs/librf_mel.so` to be pre-staged and performs no local image pulls or package downloads. CI downloads and validates the AMS GRA RF MEL shared library (e.g., MEL provider) during builder-image creation, verifies the configured Squall RF and Couloir image references, and runs a runtime image packaging smoke check, but it does not launch the compose-backed smoke stack. The smoke harness uses checked-in configs with integration-ready fallback values and passes non-empty `RF_FM_SKILL_*` environment overrides through compose.

## API documentation generation

The build exposes `host-docs` and `dev-docs` Doxygen targets. The generated input set is `include/`, `src/`, and `README.md`, which covers public headers, runtime implementation details, and the repository overview. CI publishes generated HTML as an audit artifact instead of committing generated output.

## Release bundle port contract

Runtime and devkit release bundles embed port allocations in `manifest.json`. Operators can inspect it to find the `RF_FM_SKILL_*` port variables used by compose, local smoke validation, and runtime environment overrides.
