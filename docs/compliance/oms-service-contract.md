# OMS Service Contract: RF FM Demod

## 1. Scope
* **Identification**: RF FM Demod Skill
* **Version**: 1.0.0
* **OMS Standard Version**: v2.5

This document defines the service contract for the `rf-fm-demod` in accordance with OMS v2.5. This component is an AMS GRA Skill that provides an OMS Service interface to the Mission Agnostic Service Infrastructure (MASI).

## 2. Applicable Documents
* Open Mission Systems (OMS) Standard v2.5 (OMSC-STD-001)
* Universal Command and Control Interface (UCI) Standard v2.5
* AMS GRA v2026.01

## 3. Service Identification
* **Service Name**: RF FM Demod
* **Service Vendor**: Hello World Starter Kit
* **Service Class**: Data Processor

## 4. Interfaces

### 4.1. Lifecycle & OS Facade
The `rf-fm-demod` service acts as an independent C++ executable within a container. It connects to the broader OMS ecosystem to receive position updates and publish detections (Signal Reports).

* **Startup/Shutdown**: Managed via process lifecycle within the deployment container; reads configuration, loads RF MEL dynamically, and connects to an OWP WebSocket on startup.
* **Health Monitoring**: Publishes periodic `ServiceStatus` indicating its health, reporting `NORMAL` during operation or `DEGRADED` on retryable failures.

#### Sequence Diagram

```mermaid
sequenceDiagram
    participant OS as OS / Process Supervisor
    participant SKILL as RF FM Demod
    participant OWP as UCI/OWP Server
    
    OS->>SKILL: Start Process
    activate SKILL
    SKILL->>SKILL: Load Configuration (JSON)
    
    rect rgb(240, 248, 255)
        Note right of SKILL: OWP Connection Phase
        SKILL->>OWP: WebSocket Connect (owp_uri)
        OWP-->>SKILL: 101 Switching Protocols
        SKILL->>OWP: PUB mission.service-status (INITIALIZING)
        SKILL->>OWP: SUB mission.position-report
    end
    
    SKILL->>OWP: PUB mission.service-status (NORMAL)
    
    loop Status Polling Tick
        SKILL->>OWP: PUB mission.service-status
    end

    loop IQ Processing Tick
        SKILL->>SKILL: Compute Energy
        opt Energy > Threshold & Rate Limit OK
            SKILL->>OWP: PUB mission.signal-report
        end
    end
    
    OS->>SKILL: SIGTERM / Shutdown
    SKILL->>OWP: WebSocket Close
    SKILL->>OS: Exit (0)
    deactivate SKILL
```

### 4.2. Messages Consumed (Inputs)
* `PositionReport` (UCI) - Subscribes via OWP to maintain the current location of the ownship, which is attached to detections as `CollectorKinematics`.

### 4.3. Messages Produced (Outputs)
* `ServiceStatus` (UCI) - Periodic health and state reporting for the service over OWP.
* `SignalReport` (UCI) - Published over OWP when FM audio energy exceeds the configured threshold. Contains `SignalReportID` (UUIDv5), timestamp, `Parametrics.Frequency.FrequencyAverage`, and optionally `CollectorKinematics` derived from the most recent `PositionReport`.

## 5. Security & Isolation
The service operates within the standard OMS mission package security boundary. Outbound UCI messages are built using dynamically generated UUIDv5 values based on configuration (`namespace_uuid`, `system_name`, `service_name`, `mission_name`). No secrets or credentials are included in OWP payloads.

## 6. Service Parameters
Key configuration parameters that dictate OMS interaction (loaded from JSON config):
* `owp_uri`: WebSocket URI for the UCI/OWP Server.
* `position_topic`: UCI `PositionReport` subscription topic name.
* `signal_topic`: UCI `SignalReport` publication topic name.
* `service_status_topic`: UCI `ServiceStatus` publication topic name.
* `service_status_rate_hz`: Periodic reporting rate in Hz for status publications.
* `report_rate_limit_hz`: Maximum frequency for publishing `SignalReport`.
* `energy_threshold`: Energy trigger for detection.
* `center_frequency_hz`: Injected into the `SignalReport`.
* `namespace_uuid` / `system_name` / `service_name` / `mission_name`: Used for UUIDv5 deterministic identifier generation.
