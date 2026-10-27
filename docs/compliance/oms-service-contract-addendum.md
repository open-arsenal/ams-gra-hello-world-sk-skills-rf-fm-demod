# OMS Service Contract Addendum: RF FM Demod

## 1. Scope
* **Service**: RF FM Demod
* **GRA Version**: v2026.01
* **OMS Standard**: v2.5

This document serves as the OMS Service Contract Addendum for the `rf-fm-demod` component, mapping AMS GRA requirements to the OMS implementation details as required by GRA-MPU-002.

## 2. Service Description
The `rf-fm-demod` component operates as an AMS GRA Skill. It bridges high-bandwidth raw sensor data to the Mission Agnostic Service Infrastructure (MASI) by consuming IQ samples over the AMS GRA RF MEL interface and generating energy-based detection events (`SignalReport`) over the OMS UCI/OWP messaging protocol. It also provides demodulated audio to the host platform.

## 3. AMS GRA Interfaces & Openness
* **Transport**: The service utilizes the Abstract Service Bus (ASB) equivalent via the UCI/OWP WebSocket protocol over TCP for C2 and messaging. This interface is **Open**.
* **MFA Encapsulation Layer (MEL)**: The service uses the AMS GRA RF MEL API for high-bandwidth IQ sample ingestion. This boundary is **Open** per the AMS GRA specification.

## 4. OMS Addendum

### 4.1. CAL Binding
The service utilizes a direct UCI/OWP WebSocket client implementation instead of a traditional library-based CAL binding. It conforms to the required OWP specifications for subscription, publication, and lifecycle messaging.

### 4.2. Service Abstraction
The service acts as a Data Processor. It relies on `PositionReport` data from the environment and attaches it to generated `SignalReport` detections when the detected FM signal energy crosses the configured threshold.

### 4.3. Data Exchange Constraints
* Delivery reliability: Handled by the underlying TCP/WebSocket layer for OWP communication. Rate-limiting is enforced internally by `report_rate_limit_hz` to prevent OWP flooding.
* Payload size: Standard JSON UCI payloads fit within standard WebSocket frame constraints.

## 5. Security Addendum

### 5.1. Controls & Risks
* **Security Constraints**: The service operates within the mission package security boundary. It does not accept inbound network connections, relying entirely on outbound WebSocket connections to the configured C2 broker. Outbound message content is programmatically constrained to predefined schema structures, and identities are injected via dynamically generated UUIDv5 values from the system configuration, limiting injection risks.
* **Compute Constraints**: Demodulation and decimation algorithms are CPU-bound. Bounded thread-safe queues are used for IPC to cap memory footprint.
* **Supply Chain Risks**: C++ dependencies (e.g., Boost, nlohmann-json) are managed via vcpkg and tracked during CI.

### 5.2. Application Security Testing
* **Static Application Security Testing (SAST)**: Enforced via CI pipeline linting and vulnerability checks (`container_scanning`, `kics-iac-sast`).
* **Dynamic Application Security Testing (DAST)**: Not Met - Formal DAST security tooling is not currently integrated into the CI pipeline.
