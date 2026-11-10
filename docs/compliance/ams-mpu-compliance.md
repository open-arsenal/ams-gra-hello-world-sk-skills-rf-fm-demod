# AMS GRA Service MPU Compliance Documentation: RF FM Demod

## 1. Scope
* **Unit Name**: RF FM Demod
* **MPU Type**: AMS GRA Service MPU / OMS Service MPU
* **GRA Version**: v2026.01

This document assesses the compliance of `rf-fm-demod` against the AMS GRA requirements for an AMS GRA Service MPU.

## 2. Architecture & Pattern
`rf-fm-demod` is implemented as a containerized C++20 software component that consumes raw IQ samples via the AMS GRA RF MEL interface and publishes standard Universal Command and Control Interface (UCI) messages over the Open Mission Systems (OMS) OWP messaging protocol. 

It acts as an AMS GRA Skill (AMS GRA Service MPU) deployed in a General Purpose Processor (GPP) environment.

## 3. Interfaces
* **MFA Encapsulation Layer (MEL)**: Consumes high-bandwidth `ComplexINT16` IQ frames via the AMS GRA RF MEL API (loaded dynamically at runtime via a provided `librf_mel.so`).
* **Open Mission Systems (OMS)**: Communicates via UCI/OWP WebSockets to publish `SignalReport` and `ServiceStatus` messages and subscribe to `PositionReport`.

### 3.1. RF MEL Integration Sequence

```mermaid
sequenceDiagram
    participant OS as OS / Process Supervisor
    participant SKILL as RF FM Demod
    participant RFMEL as RF MEL (librf_mel.so)
    
    OS->>SKILL: Start Process
    activate SKILL
    SKILL->>SKILL: Load Configuration (JSON)
    SKILL->>RFMEL: dlopen & load Factories
    
    rect rgb(248, 240, 255)
        Note right of SKILL: RF MEL Initialization Phase
        SKILL->>RFMEL: createAdminMEL, createC2MEL, createDataMEL
        SKILL->>RFMEL: Request VirtualAperture
        SKILL->>RFMEL: Register ProductRxEndpoint
        SKILL->>RFMEL: Submit JobRequest (ComplexINT16)
    end
    
    loop Background Thread
        SKILL->>RFMEL: Feed JobIntervals
    end

    loop IQ Processing Tick
        RFMEL-->>SKILL: setDataReadyCallback (ComplexINT16)
        SKILL->>SKILL: Demodulate & Decimate
        SKILL->>OS: Write S16_LE Audio
    end
    
    OS->>SKILL: SIGTERM / Shutdown
    deactivate SKILL
```

## 4. GRA Requirements Table

The following table assesses `rf-fm-demod` against the specific `GRA-MPU` requirements for an AMS GRA Service MPU as defined in the AMS GRA v2026.01 Architecture Volumes.

| ID | Requirement | Tier | Status / Justification |
|---|---|---|---|
| GRA-MPU-001 | Documented IAW the corresponding AMS GRA compliance template. | 1 | **Compliant**: Documented herein. |
| GRA-MPU-002 | Documented IAW the OMS Service Contract Template. | 1 | **Compliant**: Documented in `docs/compliance/oms-service-contract.md` and `docs/contracts.md`. |
| GRA-MPU-003 | Restricted to using the POSIX API for OS system calls. | 1 | **[TBD]**: Modern containerized runtimes rely on non-POSIX Linux-specific syscalls (e.g., `epoll` via Boost.Asio). Strict POSIX-only restriction conflicts with the GRA-MPU-057 requirement for OCI containers. |
| GRA-MPU-004 | Meet all of the OMS Tier 1 requirements for an OMS Service. | 1 | **Compliant**: Subscribes and publishes via OMS UCI/OWP WebSockets. |
| GRA-MPU-005 | Protect CPI cryptographically using an open implementation. | 3 | **N/A**: Does not contain Critical Program Information (CPI). |
| GRA-MPU-006 | Implement OMS AT ICD if processing CPI on built-for-export platform. | 2 | **N/A**: No CPI processed. |
| GRA-MPU-019 | Implement OMS interface IAW OMS requirements. | 1 | **Compliant**: Uses standard UCI/OWP WebSockets. |
| GRA-MPU-020 | Report normative service status message as defined by OMS. | 1 | **Compliant**: Publishes UCI `ServiceStatus` periodically. |
| GRA-MPU-021 | Generated MPU Status available on ASB CAL. | 1 | **Compliant**: Sent via UCI/OWP WebSockets. |
| GRA-MPU-022 | Use the MEL for all information exchanges between AMS GRA Services and MFAs. | 1 | **Compliant**: Exclusively uses RF MEL to receive IQ samples (`ComplexINT16`). |
| GRA-MPU-024 | Use the CDS IDD or CU IDD for all exchanges with CDS/Cryptographic Unit. | 1 | **N/A**: No CU or CDS interactions. |
| GRA-MPU-025 | Report faults with the associated fault status. | 1 | **Compliant**: Includes DEGRADED and failure status in published `ServiceStatus` on retryable faults. |
| GRA-MPU-026 | Implement Required interfaces specified IAW the AMS GRA Model. | 1 | **Compliant**: Implements OMS OWP and RF MEL interfaces. |
| GRA-MPU-027 | Implement all interfaces with the specified level of Openness. | 1 | **Compliant**: Uses standardized AMS GRA RF MEL and UCI/OWP APIs. |
| GRA-MPU-029 | Implement only interfaces in corresponding MPU interface table. | 2 | **Compliant**: Besides configured TCP PCM audio output, no other external runtime data interfaces exist. |
| GRA-MPU-030 | Document interface openness IAW the Compliance Assessment Approach. | 1 | **Compliant**: Fully open standards. |
| GRA-MPU-031 | Include a model compatible with MBSE content in the AMS GRA SK. | 2 | **Not Met**: MBSE models have not been generated for this reference component yet. |
| GRA-MPU-032 | Include a model that identifies all external MPU interfaces. | 2 | **Not Met**: MBSE models have not been generated yet. |
| GRA-MPU-041 | Document SAST results for microprocessor software source code. | 1 | **Compliant**: Enforced via CI pipeline Container Scanning and KICS SAST templates. |
| GRA-MPU-042 | Document DAST results for microprocessor software. | 1 | **Not Met**: Pipeline currently only performs SAST; DAST is not implemented in this reference architecture version. |
| GRA-MPU-046 | Automated tests with at least 50% source code structural coverage. | 1 | **Not Met**: While extensive C++ tests exist (GoogleTest), the build system does not currently instrument, measure, or enforce structural code coverage metrics. |
| GRA-MPU-051 | Include an SBOM in an open and non-proprietary format. | 1 | **Compliant**: Syft CycloneDX JSON SBOM artifacts generated by CI pipeline. |
| GRA-MPU-057 | DP targeting a GPP shall be a single OCI-compliant container. | 1 | **Compliant**: Distributed as an OCI-compliant Podman/Docker image. |

## 5. Verification & Validation
* **Verification Method**: Test / Analysis
* **Test Procedures**: Verification is handled via unit tests and an integration smoke test (`make integration-smoke`) utilizing compose-backed fixtures to trace data directly from the RF MEL to OWP publication, including audio generation validation against a golden PCM fixture.
* **Results**: Assessed automatically during pipeline execution. Generated SBOM and license artifacts prove software composition.
