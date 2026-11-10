# Architecture

RF FM Demod provides a C++ runtime executable, DSP core, UCI/OWP Data/C2 client library, and containerized build system for an FM demodulator reference implementation. The skill integrates directly against the AMS GRA RF MEL IDD, making it independent of any specific backend integration.

```mermaid
flowchart TD
    MelProvider[librf_mel.so] -->|dlopen + createAdminMEL/createC2MEL/createDataMEL| Runtime[rf-fm-demod]
    MFA[AMS GRA RF MEL MFA] -->|setDataReadyCallback ComplexINT16| Runtime
    Env[Runtime environment] -->|RF_FM_SKILL_* overrides| Runtime
    Config[JSON config file] -->|--config path| Runtime
    Registry[RF MEL registry JSON] -->|library + config| Runtime
    Runtime --> RX[Thread-Safe IQ Queue]
    RX --> CONV[MELComplex to Complex Float]
    CONV --> DSP[DSP Core]
    DSP --> DEMOD[Stateful Quadrature Demodulator]
    DEMOD --> DEC[Stateful Average Decimator]
    DEC --> PCM[S16_LE Mono PCM]
    PCM -->|configured TCP port| ffplay[host ffplay]
    CONV --> DETECT[IQ Power Detection, Audio Squelch, and Rate Limit]

    Runtime --> C2Thread[C2 Receive Thread]
    Runtime --> StatusThread[ServiceStatus Thread]
    OWP[UCI/OWP WebSocket Server] -->|MSG PositionReport| C2[C2 Client Library]
    C2Thread --> C2
    StatusThread --> C2
    C2 -->|Cached Latest PositionReport| DETECT
    DETECT -->|SignalReport JSON| C2
    C2 -->|PUB SignalReport| OWP
    C2 -->|PUB ServiceStatus| OWP

    SmokeOWP[Smoke OWP Fixture] -->|MSG PositionReport| Runtime
    Runtime -->|PUB ServiceStatus + SignalReport| SmokeOWP
    SmokeOWP --> Capture[Smoke JSONL Capture]

    SC16[Signed 16-bit IQ Fixture] --> Tests[Test Fixture Loader]
    Tests --> DSP
    Tests --> GOLDEN[Golden FM Audio Regression]
```

## Components

### Runtime executable

The `rf-fm-demod` executable is the runtime entrypoint. It requires `--config <path>`, reads RF MEL, audio, detection, rate-limit, report, and C2 settings from a JSON config file, applies environment overrides for OWP routing, connects to the UCI/OWP server, loads the selected AMS GRA MEL factories from the RF MEL registry, registers the asynchronous IQ receiver callback, opens the configured TCP audio server, and continuously writes raw signed 16-bit little-endian mono PCM to a connected TCP client.

Runtime processing uses this flow for each received frame:

1. The registered `ProductRxEndpoint` callback receives a frame of signed 16-bit complex pairs.
2. Unrecognized payloads are dropped; valid `MELComplex<int16_t>` frames are copied and pushed to a thread-safe queue.
3. The main thread pops `IqFrame` objects from the queue.
4. Convert `MELComplex<int16_t>` pairs to normalized `std::complex<float>` samples and compute mean-square normalized IQ power (`I² + Q²`) across the frame.
5. Run the stateful quadrature demodulator.
6. Run the stateful average decimator using the configured IQ-to-audio sample-rate ratio.
7. Compute mean-square audio energy for the decimated audio window for diagnostic logging, and squelch (mute) the audio window when normalized IQ power does not exceed `energy_threshold`.
8. Convert normalized float audio to S16_LE PCM bytes and write them to the connected audio TCP client.
9. When normalized IQ power exceeds the configured `energy_threshold` and the report rate limit allows publication, build and publish a UCI `SignalReport`.

Diagnostics, retry warnings, and fatal startup errors are written to standard error. Raw audio is written only to the configured audio output TCP port, which can be consumed by `ffplay`.

### DSP core

The DSP core is implemented as a C++20 static library. It exposes:

- stateful quadrature demodulation over `std::complex<float>` IQ samples
- stateless exact-window average decimation for bounded data
- stateful average decimation for streaming data
- mean-square power calculation
- strict greater-than energy-threshold detection

The demodulator retains the previous IQ sample across calls so block boundaries preserve phase continuity. The streaming decimator retains incomplete tail samples across calls so runtime audio output does not lose samples at RF MEL callback boundaries. Real-capture regression coverage regenerates 48 kHz signed 16-bit mono audio from the checked-in IQ fixture and compares it with a manually validated golden audio fixture.

### RF MEL integration

The runtime integrates with AMS GRA RF MEL through `AdminMEL`, `C2MEL`, and `DataMEL`. It reads the RF MEL registry entry matching `rf_mel_id`, loads that entry's `library` with `dlopen`, resolves the `createAdminMEL`, `createC2MEL`, and `createDataMEL` symbols with `dlsym`, and passes the entry `config` value to the factories. Internal routing addresses and gRPC resolutions are supplied directly to the loaded library by the `provider.json` deployment file, entirely bypassing the Skill's environment variables logic.

After creating and registering the `ProductRxEndpoint` callback, the runtime requests a `VirtualAperture` via `C2MEL` and builds a `JobRequest` targeting the aperture's RX element group. It requests `JobDataFormat::ComplexINT16`; the RF backend (MFA) feeding RF MEL must use `[format_conversion] target_format = "complex_int16"` and the same sample rate as `iq_sample_rate_hz`. To maintain a continuous receive timeline without overflowing IDD limits, a background thread periodically feeds `JobInterval` segments via `JobDetail::addJobIntervals`.

Because callback invocation is controlled by the RF MEL provider and may be asynchronous, the callback immediately copies the `MELComplex<int16_t>` data into a bounded `ThreadSafeIqQueue` whose lifetime is tied to the endpoint registration. The main loop continuously pops from this queue, converting and feeding samples into the DSP core. Empty or unrecognized payloads log a warning and are dropped.

### Detection and reporting

The runtime applies mean-square power detection to each normalized complex IQ frame (`mean((I / 32768)² + (Q / 32768)²)` before the phase-difference FM discriminator). When a frame's normalized IQ power does not exceed `energy_threshold`, the runtime squelches (zeroes) the decimated audio window to suppress phase-discriminator hiss and withholds `SignalReport` publication. A report is eligible only when the frame's normalized IQ power is strictly greater than `energy_threshold`. `report_rate_limit_hz` limits the maximum publication rate; the first detection is publishable immediately, and later detections must satisfy the configured minimum interval.

Published reports include:

- configured UCI system, signal report, and signal UUIDs
- current UTC report timestamp
- configured UCI schema version
- configured RF center frequency in `Parametrics.Frequency.FrequencyAverage`
- latest `PositionReport` coordinates in `CollectorKinematics` when available

When no `PositionReport` has been received, the runtime publishes the detection without `CollectorKinematics`.

### C2 client library

The C2 client is implemented as a C++20 static library. It exposes a synchronous UCI/OWP WebSocket client that:

- upgrades with the `owp` WebSocket subprotocol
- opens separate OWP sessions for `PositionReport` subscription and `SignalReport` publication
- sends `INIT` with caller-provided service ID, OWP versions, and UCI schema version on each session
- subscribes to caller-provided `PositionReport` topic settings
- caches the latest received `PositionReport` JSON message
- publishes caller-provided `SignalReport` JSON messages to the configured signal topic
- builds minimal or RF-enriched UCI `SignalReport` structures suitable for UCI schema validation

Protocol errors, malformed frames, `-ERR` responses, operation timeouts, and transport read/write failures stop the current runtime attempt and are retried.

### Runtime threading

Each runtime attempt connects C2, publishes `INITIALIZING`, initializes RF MEL, registers the receive callback, requests the Virtual Aperture and Job, then starts a C2 receive thread, a periodic `ServiceStatus` publication thread, and a `JobInterval` feeder thread. The periodic state is `NORMAL` while the runtime is ready. Retryable failures in any background thread are recorded and cause the main runtime attempt to publish a best-effort `DEGRADED` status, close C2, tear down RF MEL resources, sleep briefly, and retry. RF MEL providers invoke the registered data-ready callback when new IQ data is available. The main thread polls the `ThreadSafeIqQueue` for incoming payloads, performing DSP, audio output, detection, rate limiting, and `SignalReport` publication. The C2 client uses separate receive and publish WebSocket sessions so a blocked subscription read does not prevent publication.

### Build and validation

The project uses CMake and vcpkg for C++ builds and dependencies. The `Containerfile` builds a vcpkg-backed C++ toolchain image pinned to the configured vcpkg ref.

Foundational source build and validation targets compile and test the RF FM Demod skill without requiring a MEL provider release artifact. MEL-specific validation and runtime image packaging validate `vendor/libs/librf_mel.so`. The validator requires a real AMS GRA RF MEL ELF shared object for the current architecture with `createAdminMEL`, `createC2MEL`, and `createDataMEL` exports. Runtime startup uses `createC2MEL` for Virtual Aperture and Job Interface control, and `createDataMEL` for IQ delivery. The build does not create placeholder shared objects.

The runtime is built without linking against the AMS GRA RF MEL shared library (e.g., MEL provider). Runtime deployments provide `librf_mel.so` at the path named by `config/rf_mel_registry.json`; the default container path is `/usr/lib64/librf_mel.so`. The AMS GRA interfaces and libraries (`mel`, `rfmel`, `math`, `vita`) are retrieved from their respective authoritative repositories ([interfaces/rf-mel](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/interfaces/rf-mel), [interfaces/ir-mel](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/interfaces/ir-mel), [libraries/ams-math](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/libraries/ams-math), and [libraries/ams-vita](https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/libraries/ams-vita)) and built alongside the project.

The MEL integration validation target runs a compose-backed smoke test. The smoke test starts the current source build from the dev build volume, the configured Squall RF image, the configured Couloir image, and `la-cal-mock-server` from the configured `la-cal-harness` image. It passes only after the fixture captures at least one `ServiceStatus` and one `SignalReport`, which proves `ComplexINT16` IQ samples flowed through DSP, detection, and OWP publication.

CI downloads and validates `vendor/libs/librf_mel.so` during builder-image creation. Runtime image packaging verifies the configured Squall RF and Couloir image references are available and runs a packaging smoke check against the built image, but CI does not start the compose-backed smoke stack or dependent services. CI also scans runtime and builder images and publishes generated Doxygen API docs from the audit job.
