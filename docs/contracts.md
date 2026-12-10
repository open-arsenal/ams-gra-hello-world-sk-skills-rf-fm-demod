# External Interface Contracts

The RF FM Demod skill is explicitly integrated against the AMS GRA RF MEL IDD. The AMS GRA interfaces and libraries are retrieved from authoritative repositories (e.g., [interfaces/rf-mel](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/interfaces/rf-mel), [interfaces/ir-mel](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/interfaces/ir-mel), [libraries/ams-math](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/libraries/ams-math), and [libraries/ams-vita](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/libraries/ams-vita)).

## Inputs

### Runtime command line

- **Direction:** Input
- **External party:** Operator, shell, process supervisor, or container runtime
- **Transport:** Process arguments
- **Schema:** `rf-fm-demod --config <path>`
- **Validation:** Exactly one `--config <path>` argument pair is required. The path must be non-empty.
- **Error handling:** Invalid usage exits with code `2` and writes usage text to standard error.
- **Security:** The config path is treated as local process input. Secrets are not accepted through command-line arguments.

### JSON configuration file

- **Direction:** Input
- **External party:** Operator, deployment configuration, or mounted container file
- **Transport:** Local file read from the path supplied by `--config`
- **Schema:** JSON object with required fields:
  - `rf_mel_registry_path`: string
  - `rf_mel_id`: integer
  - `iq_sample_rate_hz`: integer
  - `audio_sample_rate_hz`: integer
  - `audio_output_tcp_port`: integer (optional)
  - `owp_uri`: string
  - `owp_service_id`: string
  - `owp_schema_version`: string
  - `owp_versions`: string array
  - `virtual_aperture_definition_id`: integer
  - `capability_ids`: string array
  - `position_subscription_id`: string
  - `position_topic`: string
  - `signal_topic`: string
  - `service_status_topic`: string
  - `energy_threshold`: number
  - `report_rate_limit_hz`: number
  - `service_status_rate_hz`: number
  - `center_frequency_hz`: number
  - `system_name`: string
  - `service_name`: string
  - `mission_name`: string
  - `namespace_uuid`: string
- **Validation:** `rf_mel_registry_path`, `owp_uri`, `owp_service_id`, `owp_schema_version`, `position_subscription_id`, `position_topic`, `signal_topic`, `service_status_topic`, `system_name`, `service_name`, `mission_name`, and `namespace_uuid` must be present and non-empty strings. `rf_mel_id` and `virtual_aperture_definition_id` must be present and integers. `capability_ids` must be an array of UCI UUID string capabilities (may be empty). Path existence and matching-entry validation occur during RF MEL initialization. `owp_uri` must use `ws://<ipv4>:<port>` or `ws://<ipv4>:<port>/<path>` with port in `1..65535`; hostnames are unsupported. Both sample-rate fields must be positive 32-bit integers, and `iq_sample_rate_hz` must be an integer multiple of `audio_sample_rate_hz`. OWP identifiers must contain only letters, digits, `_`, `-`, or `.`. `owp_versions` must be a non-empty array of non-empty strings. Numeric report settings must be positive finite numbers. The `namespace_uuid` field must be a UCI UUID string: the nil UUID or RFC 4122 version 1-5 variant 1. `RF_FM_SKILL_OWP_URI`, `RF_FM_SKILL_OWP_PORT`, `RF_FM_SKILL_MISSION_NAME`, and `NAMESPACE_UUID` override their corresponding config fields when present.
- **Error handling:** Unreadable files, malformed JSON, missing required fields, invalid sample rates, invalid C2 settings, invalid report settings, or invalid UUIDs exit non-zero and write an error to standard error. OWP connection failures after configuration is loaded stop the current runtime attempt, are logged, and are retried indefinitely.
- **Security:** No secrets are required or logged.
- **UUIDv5 Resolution Strategy:** Instead of manual configuration, UCI identifiers are generated on-the-fly using RFC 4122 Version 5 (Name-based, SHA-1). The runtime computes base identifiers from the namespace UUID (`NAMESPACE_UUID` environment variable or the required `namespace_uuid` config value), `system_name`, `service_name`, and `mission_name`. The identity for `SystemID` is the `system_name`. The identity for `ServiceID` is dynamically generated as `system_name + ".service." + service_name`. For example, `ServiceID` is `UUIDv5(namespace_uuid, system_name + ".service." + service_name)`, `SystemID` is `UUIDv5(namespace_uuid, system_name)`, and `MissionID` is `UUIDv5(namespace_uuid, mission_name)`. Dynamic message identifiers like `SignalReportID` and `SignalID` are generated in the service's namespace using a per-run nonce, detection UTC timestamp, and monotonic report count, e.g., `UUIDv5(ServiceID, "SignalReport." + run_nonce + "." + timestamp + "." + count)`.

### Runtime environment variables

- **Direction:** Input
- **External party:** Operator, shell, process supervisor, or container runtime
- **Transport:** Process environment
- **Schema:**
  - `RF_FM_SKILL_OWP_URI`: optional OWP WebSocket URI override for `owp_uri`.
  - `RF_FM_SKILL_OWP_PORT`: optional TCP port override for the effective OWP WebSocket URI.
  - `RF_FM_SKILL_MISSION_NAME`: optional mission name override used to generate the UCI `MissionID` in `ServiceStatus` headers.
  - `RF_FM_SKILL_LOG_LEVEL`: optional runtime log level. Accepted values are `info`, `debug`, and `trace`; unset defaults to `info`.
  - `NAMESPACE_UUID`: optional override for the namespace UUID used by runtime UCI UUID generation.
- **Validation:** Runtime startup rejects empty `RF_FM_SKILL_*` environment values, invalid `RF_FM_SKILL_OWP_PORT`, invalid OWP URI after environment override, or unsupported `RF_FM_SKILL_LOG_LEVEL` values. `NAMESPACE_UUID`, when present, must be a UCI UUID string.
- **Error handling:** Invalid environment exits non-zero and writes a clear error to standard error.
- **Security:** No secrets are required. Environment values may be visible to local process inspection tools.

### RF MEL registry file

- **Direction:** Input
- **External party:** Operator or deployment configuration
- **Transport:** Local JSON file read from `rf_mel_registry_path`
- **Schema:** JSON object keyed by RF MEL ID string. Each entry value is an object with `config` and `library` string fields, for example `{ "1": { "config": "config.json", "library": "/usr/lib64/librf_mel.so" } }`.
- **Validation:** The runtime selects the object whose key matches `rf_mel_id`. The selected entry must include non-empty `config` and `library` string fields. The `library` path must open with `dlopen`, export `createAdminMEL`, `createC2MEL`, and `createDataMEL`, and return non-null MEL instances from those factories.
- **Error handling:** Missing files, malformed JSON, non-object registries, missing matching entries, invalid entry fields, dynamic-loader failures, missing factory exports, and null factory results are fatal startup errors.
- **Security:** The registry can direct the process to load a shared library. Operators must provide trusted registry files and trusted RF MEL libraries.

### AMS GRA RF MEL shared library (e.g., MEL provider) artifact

- **Direction:** Input
- **External party:** Operator for MEL integration validation; CI package download for runtime image packaging
- **Transport:** Local shared library file at `vendor/libs/librf_mel.so` before MEL-specific validation or runtime image packaging, installed into the runtime image at `/usr/lib64/librf_mel.so`
- **Schema:** AMS GRA RF MEL ELF shared object for the current build architecture.
- **Validation:** MEL-specific validation and runtime image packaging require a non-empty ELF `DYN` file whose `Machine` value matches the build architecture and whose dynamic symbol table exports `createAdminMEL`, `createC2MEL`, and `createDataMEL`. Foundational source build and validation targets do not require the MEL provider artifact.
- **Error handling:** Missing files, empty files, non-ELF content, wrong-architecture files, and missing exports fail MEL-specific validation or runtime image packaging.
- **Security:** The shared library is executable code loaded into the runtime process. Operators and CI must provide a trusted Squall MEL package artifact.

### Squall RF, Couloir, and LA-CAL Harness image references

- **Direction:** Input
- **External party:** Local operator for smoke validation; CI image registry for availability checks
- **Transport:** Local container image store for smoke validation; container registry pull during CI runtime image packaging
- **Schema:** Squall RF image `$(SQUALL_MEL_REGISTRY)/rf:$(SQUALL_MEL_VERSION)`, Couloir image `$(SQUALL_MEL_REGISTRY)/couloir:$(SQUALL_MEL_VERSION)`, and LA-CAL Harness image `$(LA_CAL_HARNESS_IMAGE)`.
- **Validation:** The local smoke runner checks that all required images exist locally before starting compose. Local validation does not pull images or download packages. CI verifies the Squall image references are available but does not start the compose-backed smoke stack.
- **Error handling:** Missing local images fail smoke validation with an artifact staging error before compose starts. Unavailable CI image references fail runtime image packaging before release publication.
- **Security:** Images contain executable code and must come from trusted release sources.

### AMS GRA RF MEL IQ Input

- **Direction:** Input
- **External party:** AMS GRA RF MEL (MFA)
- **Transport:** Dynamic AMS GRA MEL Job Interface (`ProductRxEndpoint`)
- **Schema:** The runtime requests `JobDataFormat::ComplexINT16` and registers `setDataReadyCallback` to receive a `JobDataPointer` of type `MELComplex<int16_t>*`. The callback count is the number of complex IQ samples, not the number of bytes. Each sample contains signed 16-bit I and Q components.
- **Validation:** The runtime requests `VirtualAperture` via C2MEL and creates the Product Rx endpoint with a bounded retry. It then builds a `JobRequest` attaching the `ProductRxEndpoint` ID to the Virtual Aperture's RX element group, and submits it to the `JobInterface`. Incoming callback payloads must contain the expected `MELComplex<int16_t>*` format and a count from `1` to `65536` complex samples. Valid samples are copied into a thread-safe frame queue. Empty frames, oversized frames, and unrecognized job formats are logged and dropped. The runtime maintains continuous execution by spawning a background thread that periodically feeds `ReceiveEvent` configurations inside `JobInterval` allocations via `addJobIntervals`. The RF backend (MFA) configuration feeding RF MEL must set `[format_conversion] target_format = "complex_int16"`, and its sample rate must match `iq_sample_rate_hz` in the RF FM Demod JSON config.
- **Error handling:** Missing or malformed RF MEL registries, dynamic-loader failures, missing factory symbols, null MEL factory results, and structurally unavailable Job interfaces are fatal startup errors. `ProductRxEndpoint` creation failures after bounded local attempts, RF MEL rejection of the Virtual Aperture or JobRequest, audio output failures, and IQ starvation for 5 seconds stop the current runtime attempt, publish a best-effort degraded `ServiceStatus` when C2 remains available, tear down runtime resources, and retry indefinitely.
- **Security:** Endpoints are registered using the AMS GRA framework based on the deployed capability configuration.
- **Reliability semantics:** The integration polls a bounded concurrent queue. If the main thread cannot keep up with MEL delivery, the queue drops the oldest frames to maintain recent data throughput.

### Signed 16-bit IQ test fixture

- **Direction:** Input
- **External party:** Recorded RTL-SDR capture data used by the test suite
- **Transport:** Local file
- **Schema:** Signed 16-bit little-endian interleaved IQ samples: `I0 Q0 I1 Q1 ...`
- **Validation:** Tests read the checked-in fixture as complete four-byte complex samples.
- **Error handling:** Tests fail if the fixture cannot be opened or does not contain complete complex samples.
- **Security:** Fixture data is static repository content.

### Golden demodulated audio fixture

- **Direction:** Input
- **External party:** Manually validated FM audio generated from the signed 16-bit IQ fixture
- **Transport:** Local file
- **Schema:** Raw signed 16-bit little-endian mono PCM at 48 kHz.
- **Validation:** Tests regenerate demodulated audio from the IQ fixture and compare it with the golden PCM fixture using sample-count, fingerprint, near-match, RMS, and zero-crossing assertions.
- **Error handling:** Tests fail if the golden audio fixture cannot be opened, has an invalid sample layout, or no longer matches regenerated audio within the accepted tolerance.
- **Security:** Fixture data is static repository content.

### UCI PositionReport subscription

- **Direction:** Input
- **External party:** UCI/OWP WebSocket server
- **Transport:** WebSocket over `ws://` with the `owp` subprotocol
- **Schema:** OWP text frames on the subscription session. The client sends `INIT <json>` and `SUB <sid> PositionReport <topic>`, then accepts `MSG <sid> <json>` payloads with a single `PositionReport` root object.
- **Validation:** The client validates configured OWP identifiers, requires the selected WebSocket subprotocol to be `owp`, parses `INFO` and `PositionReport` JSON payloads, and rejects `MSG` frames for unexpected subscription IDs. Received position reports must contain `PositionReport.MessageData.InertialState.Position.Latitude`, `Longitude`, `Altitude`, and `Timestamp` before they are cached for signal report enrichment.
- **Error handling:** Malformed frames, `-ERR` responses, non-text WebSocket frames, disconnects, operation timeouts, and read/write failures stop the current runtime attempt, are logged, and are retried.
- **Security:** Service ID and topics are caller-provided. No secrets are logged or written by the client library.

## Outputs

### Raw PCM audio stream

- **Direction:** Output
- **External party:** `ffplay` or another raw PCM TCP client
- **Transport:** Configured TCP listener (`audio_output_tcp_port`) binding to `RF_FM_SKILL_AUDIO_TCP_ADDRESS` (defaults to `127.0.0.1` in code, `0.0.0.0` in `Containerfile`).
- **Schema:** Raw signed 16-bit little-endian mono PCM at `audio_sample_rate_hz`. Decimated audio windows from IQ frames whose normalized power does not exceed `energy_threshold` are squelched (zeroed).
- **Validation:** Operators must pass matching raw-format settings to the consumer, for example `ffplay -fflags nobuffer -f s16le -ar 32000 -ch_layout mono tcp://127.0.0.1:21602` for 32 kHz output from the default TCP port.
- **Error handling:** TCP socket read/write failures and disconnects are logged, but the skill continues running and drops audio until another client connects.
- **Security:** No secrets or configuration values are written to the audio stream.

### Smoke test OWP capture

- **Direction:** Output
- **External party:** Local smoke validation runner
- **Transport:** Local JSONL file under `build/integration-smoke/owp.jsonl`
- **Schema:** One JSON object per line with a `frame` string containing the raw OWP text frame observed by the fixture.
- **Validation:** The smoke runner parses captured `PUB` frames and requires at least one `ServiceStatus` payload and one `SignalReport` payload.
- **Error handling:** Missing captures, malformed capture records, missing `ServiceStatus`, or missing `SignalReport` fail smoke validation with an OWP assertion error.
- **Security:** The capture contains local test messages and generated identifiers. It does not contain credentials or secrets.

### Runtime errors

- **Direction:** Output
- **External party:** Process supervisor, shell, or container runtime collecting stderr
- **Transport:** Standard error
- **Schema:** spdlog-formatted UTF-8 text describing invalid usage, configuration failure, malformed IQ input, audio output failure, C2 failure, or report publication failure.
- **Validation:** Not applicable
- **Error handling:** Startup failures exit non-zero after writing the error. Retryable runtime failures are logged, may publish a best-effort degraded `ServiceStatus`, and are retried indefinitely.
- **Security:** Error text may include the configured file path or OWP error text, but does not include config contents or secrets.

### Runtime logs

- **Direction:** Output
- **External party:** Process supervisor, shell, or container runtime collecting stderr
- **Transport:** Standard error
- **Schema:** spdlog-formatted UTF-8 text. `RF_FM_SKILL_LOG_LEVEL` selects `info`, `debug`, or `trace`. `info` logs lifecycle events, RF MEL operating-state changes, first IQ receipt, periodic 60s `SignalReport` publication summaries, and retry warnings. `debug` adds per-report `SignalReport` logs, periodic IQ throughput, RF gate, and ServiceStatus publication diagnostics. `trace` is accepted for verbose compatibility with related components.
- **Validation:** Empty or unsupported log levels are startup errors.
- **Error handling:** Startup failures exit non-zero after writing the error. Retryable runtime C2, ServiceStatus, audio, RF MEL endpoint, RF MEL operating-state rejection, and IQ starvation failures are logged, reported through a best-effort degraded `ServiceStatus` when possible, and retried indefinitely.
- **Security:** Error text may include the configured file path or C2 endpoint, but does not include config contents or secrets.

### UCI SignalReport publication

- **Direction:** Output
- **External party:** UCI/OWP WebSocket server
- **Transport:** WebSocket over `ws://` with the `owp` subprotocol
- **Schema:** OWP `PUB <topic> <json>` text frames on the publication session. Published payloads contain a single `SignalReport` root object with required security, message header, `SignalReportID`, and `Signal` fields. RF detections include `SignalReport.MessageData.Signal[0].Parametrics.Frequency.FrequencyAverage` set to `center_frequency_hz`. When a `PositionReport` has been received, detections also include `SignalReport.MessageData.Signal[0].CollectorKinematics[0].PlatformKinematics.Position.FixedPoint` copied from the latest position report.
- **Validation:** The client validates configured OWP identifiers and rejects publish payloads that do not have a single `SignalReport` root object. `center_frequency_hz` must be positive and finite. `CollectorKinematics` is omitted when no position report has been received.
- **Error handling:** `-ERR` responses, malformed acknowledgments, disconnects, operation timeouts, and read/write failures stop the current runtime attempt, are logged, and are retried.
- **Security:** Report IDs, timestamps, topics, and service identifiers are supplied by the caller. The client does not add credentials or secrets to OWP frames.
- **Reliability semantics:** Publications are attempted at most once per eligible detection. The OWP server accepts a valid publication for routing, but delivery to subscribers is server-defined best effort.
- **Rate limiting:** `report_rate_limit_hz` caps the maximum publication rate. Detections that occur before the minimum interval has elapsed are not published.

### UCI ServiceStatus publication

- **Direction:** Output
- **External party:** UCI/OWP WebSocket server
- **Transport:** WebSocket over `ws://` with the `owp` subprotocol
- **Schema:** OWP `PUB <topic> <json>` text frames on the publication session. Published payloads contain a single `ServiceStatus` root object indicating the operational health and uptime of the service. `ServiceStatus.MessageHeader` includes `MissionID`, `SystemID`, `ServiceID`, timestamp, schema version, and live mode.
- **Validation:** The client rejects publish payloads that do not have a single `ServiceStatus` root object.
- **Error handling:** `-ERR` responses, malformed acknowledgments, disconnects, operation timeouts, and read/write failures stop the current runtime attempt, are logged, and are retried.
- **Security:** The payload uses unclassified generic markings and includes `MissionID`, `SystemID`, and `ServiceID`. No credentials or secrets are added.
- **Reliability semantics:** Periodic continuous publication at `service_status_rate_hz` starting with `INITIALIZING` and transitioning to `NORMAL`. Retryable runtime failures publish best-effort `DEGRADED` before the runtime attempt is torn down when C2 remains available. Delivery to subscribers is server-defined best effort.
