# Architecture Dependency Map

Auto-generated from the real C++ `#include` graph and 5-field responsibility headers by
`ci/checks/architecture_graph.py`. Verified on every PR (`ci/jobs/static.sh`): any drift
between code and diagrams fails the static gate.

## 1. Layer Rank Graph (Acyclic DAG)

Dependencies strictly descend in rank (`Rank 4 -> Rank 0`). Same-rank layers never depend
on each other, and `domain`, `serialization`, and `app` include zero OS/system headers.

```mermaid
flowchart TD
    layer_apps["apps (Rank 4)"]
    layer_app["app (Rank 3)"]
    layer_queue["queue (Rank 2)"]
    layer_uplink["uplink (Rank 2)"]
    layer_acquisition["acquisition (Rank 1)"]
    layer_serialization["serialization (Rank 1)"]
    layer_domain["domain (Rank 0)"]
    layer_platform["platform (Rank 0)"]
    layer_acquisition --> layer_domain
    layer_acquisition --> layer_platform
    layer_app --> layer_acquisition
    layer_app --> layer_domain
    layer_app --> layer_platform
    layer_app --> layer_queue
    layer_app --> layer_uplink
    layer_apps --> layer_acquisition
    layer_apps --> layer_app
    layer_apps --> layer_domain
    layer_apps --> layer_platform
    layer_apps --> layer_queue
    layer_apps --> layer_uplink
    layer_queue --> layer_domain
    layer_queue --> layer_platform
    layer_queue --> layer_serialization
    layer_serialization --> layer_domain
    layer_serialization --> layer_platform
    layer_uplink --> layer_domain
    layer_uplink --> layer_platform
    layer_uplink --> layer_serialization
```

## 2. Intra-Component Specialist and Orchestrator Graphs

Critical adapters are decomposed into single-responsibility **private specialists**
(living in `src/<layer>/`, inaccessible across layers) coordinated by a thin
**orchestrator** that implements the public port.

### Acquisition (`acquisition/`)

```mermaid
flowchart LR
    acquisition_j1939["acquisition/j1939 (specialist, public)"]
    acquisition_reading_source["acquisition/reading_source (port, public)"]
    acquisition_simulated_reading_source["acquisition/simulated_reading_source (specialist, public)"]
    acquisition_socketcan_io["acquisition/socketcan_io (specialist, private)"]
    acquisition_socketcan_reading_source["acquisition/socketcan_reading_source (orchestrator, public)"]
    domain_equipment["domain/equipment (specialist)"]
    domain_reading["domain/reading (specialist)"]
    domain_sequence_generator["domain/sequence_generator (specialist)"]
    domain_spn["domain/spn (specialist)"]
    domain_timestamp["domain/timestamp (specialist)"]
    platform_posix_error["platform/posix_error (specialist)"]
    acquisition_j1939 --> domain_spn
    acquisition_reading_source --> domain_reading
    acquisition_simulated_reading_source --> acquisition_j1939
    acquisition_simulated_reading_source --> acquisition_reading_source
    acquisition_simulated_reading_source --> domain_equipment
    acquisition_simulated_reading_source --> domain_reading
    acquisition_simulated_reading_source --> domain_sequence_generator
    acquisition_simulated_reading_source --> domain_timestamp
    acquisition_socketcan_io --> acquisition_j1939
    acquisition_socketcan_io --> domain_timestamp
    acquisition_socketcan_io --> platform_posix_error
    acquisition_socketcan_reading_source --> acquisition_j1939
    acquisition_socketcan_reading_source --> acquisition_reading_source
    acquisition_socketcan_reading_source --> acquisition_socketcan_io
    acquisition_socketcan_reading_source --> domain_equipment
    acquisition_socketcan_reading_source --> domain_reading
    acquisition_socketcan_reading_source --> domain_sequence_generator
    acquisition_socketcan_reading_source --> domain_timestamp
```

### Durable Queue (`queue/`)

```mermaid
flowchart LR
    queue_in_memory_reading_queue["queue/in_memory_reading_queue (specialist, public)"]
    queue_journal_file["queue/journal_file (specialist, private)"]
    queue_journal_format["queue/journal_format (specialist, private)"]
    queue_journal_reading_queue["queue/journal_reading_queue (orchestrator, public)"]
    queue_reading_queue["queue/reading_queue (port, public)"]
    domain_equipment["domain/equipment (specialist)"]
    domain_reading["domain/reading (specialist)"]
    platform_crc32["platform/crc32 (specialist)"]
    platform_number_scanning["platform/number_scanning (specialist)"]
    platform_posix_error["platform/posix_error (specialist)"]
    serialization_reading_json["serialization/reading_json (specialist)"]
    queue_in_memory_reading_queue --> domain_reading
    queue_in_memory_reading_queue --> queue_reading_queue
    queue_journal_file --> platform_posix_error
    queue_journal_format --> domain_equipment
    queue_journal_format --> domain_reading
    queue_journal_format --> platform_crc32
    queue_journal_format --> platform_number_scanning
    queue_journal_format --> serialization_reading_json
    queue_journal_reading_queue --> domain_equipment
    queue_journal_reading_queue --> domain_reading
    queue_journal_reading_queue --> platform_posix_error
    queue_journal_reading_queue --> queue_journal_file
    queue_journal_reading_queue --> queue_journal_format
    queue_journal_reading_queue --> queue_reading_queue
    queue_journal_reading_queue --> serialization_reading_json
    queue_reading_queue --> domain_reading
```

### MQTT Uplink (`uplink/`)

```mermaid
flowchart LR
    uplink_mqtt_codec["uplink/mqtt_codec (specialist, public)"]
    uplink_mqtt_reading_publisher["uplink/mqtt_reading_publisher (orchestrator, public)"]
    uplink_reading_publisher["uplink/reading_publisher (port, public)"]
    uplink_reconnect_backoff["uplink/reconnect_backoff (specialist, private)"]
    uplink_tcp_transport["uplink/tcp_transport (specialist, private)"]
    domain_reading["domain/reading (specialist)"]
    platform_posix_error["platform/posix_error (specialist)"]
    serialization_reading_json["serialization/reading_json (specialist)"]
    uplink_mqtt_reading_publisher --> domain_reading
    uplink_mqtt_reading_publisher --> serialization_reading_json
    uplink_mqtt_reading_publisher --> uplink_mqtt_codec
    uplink_mqtt_reading_publisher --> uplink_reading_publisher
    uplink_mqtt_reading_publisher --> uplink_reconnect_backoff
    uplink_mqtt_reading_publisher --> uplink_tcp_transport
    uplink_reading_publisher --> domain_reading
    uplink_tcp_transport --> platform_posix_error
    uplink_tcp_transport --> uplink_mqtt_codec
```

### Application Core and Composition Root (`app/` + `apps/`)

```mermaid
flowchart LR
    app_collector["app/collector (coordinator, public)"]
    app_config["app/config (specialist, public)"]
    apps_dauercollect["apps/dauercollect (composition root, entry)"]
    acquisition_j1939["acquisition/j1939 (specialist)"]
    acquisition_reading_source["acquisition/reading_source (port)"]
    acquisition_simulated_reading_source["acquisition/simulated_reading_source (specialist)"]
    acquisition_socketcan_reading_source["acquisition/socketcan_reading_source (orchestrator)"]
    domain_equipment["domain/equipment (specialist)"]
    domain_reading["domain/reading (specialist)"]
    domain_sequence_generator["domain/sequence_generator (specialist)"]
    platform_logging["platform/logging (specialist)"]
    platform_number_scanning["platform/number_scanning (specialist)"]
    platform_signal_handling["platform/signal_handling (specialist)"]
    queue_journal_reading_queue["queue/journal_reading_queue (orchestrator)"]
    queue_reading_queue["queue/reading_queue (port)"]
    uplink_mqtt_reading_publisher["uplink/mqtt_reading_publisher (orchestrator)"]
    uplink_reading_publisher["uplink/reading_publisher (port)"]
    app_collector --> acquisition_reading_source
    app_collector --> queue_reading_queue
    app_collector --> uplink_reading_publisher
    app_config --> domain_equipment
    app_config --> platform_number_scanning
    apps_dauercollect --> acquisition_j1939
    apps_dauercollect --> acquisition_reading_source
    apps_dauercollect --> acquisition_simulated_reading_source
    apps_dauercollect --> acquisition_socketcan_reading_source
    apps_dauercollect --> app_collector
    apps_dauercollect --> app_config
    apps_dauercollect --> domain_equipment
    apps_dauercollect --> domain_reading
    apps_dauercollect --> domain_sequence_generator
    apps_dauercollect --> platform_logging
    apps_dauercollect --> platform_signal_handling
    apps_dauercollect --> queue_journal_reading_queue
    apps_dauercollect --> uplink_mqtt_reading_publisher
```

## 3. Complete Production Unit Inventory

Every production `.hpp`/`.cpp` pair counts as one architectural unit
([08-responsibilities.md](engineering/08-responsibilities.md)).

| Rank | Unit | Role | Visibility | LOC | Criticality | Responsibility | Direct Dependencies |
|---|---|---|---|---:|---|---|---|
| 0 | `domain/equipment` | specialist | public | 126 | data, security [provisional] | Enforce a safe ASCII identifier alphabet for fleet and equipment names so MQTT topics and JSON fields never require escaping or risk wildcard injection. | -- |
| 0 | `domain/reading` | specialist | public | 131 | data [provisional] | Represent an immutable telemetry reading preserving raw value, millisecond-normalized acquisition timestamp, identity, SPN, and sequence without transformation. | `domain/equipment`, `domain/spn`, `domain/timestamp` |
| 0 | `domain/sequence_generator` | specialist | public | 106 | data [provisional] | Maintain per-equipment strictly monotonic 64-bit sequence counters with watermark recovery across restarts and overflow protection. | `domain/equipment`, `domain/reading` |
| 0 | `domain/spn` | specialist | public | 51 | data [provisional] | Provide a strongly typed J1939 Suspect Parameter Number (SPN) wrapper to prevent confusing parameter identifiers with raw values or sequence counts. | -- |
| 0 | `domain/timestamp` | specialist | public | 160 | data, security [provisional] | Format and strictly parse UTC ISO 8601 millisecond timestamps with range validation against representable `system_clock` bounds. | -- |
| 0 | `platform/crc32` | specialist | public | 92 | data [provisional] | Compute IEEE 802.3 CRC-32 checksums over arbitrary byte sequences to detect torn or corrupted on-disk journal records. | -- |
| 0 | `platform/logging` | specialist | public | 100 | degraded [provisional] | Emit systemd-journald priority-prefixed log lines to stderr with an optional debug verbosity toggle. | -- |
| 0 | `platform/number_scanning` | specialist | public | 149 | data, security [provisional] | Parse canonical unsigned decimal and fixed-width hexadecimal integers without locale dependence, leading-zero ambiguity, or silent narrowing. | -- |
| 0 | `platform/posix_error` | specialist | public | 38 | availability [provisional] | Translate Linux/POSIX errno values into portable non-blocking checks and human-readable error descriptions without duplicating errno formatting across adapters. | -- |
| 0 | `platform/signal_handling` | specialist | public | 85 | availability [provisional] | Install async-signal-safe POSIX shutdown signal handlers (`SIGINT`, `SIGTERM`, and ignored `SIGPIPE`) and expose a process-wide shutdown flag. | -- |
| 1 | `acquisition/j1939` | specialist | public | 296 | data, security [provisional] | Decode 29-bit SAE J1939 CAN identifiers and extract raw little-endian SPN values for supported broadcast PGNs while filtering unavailable and sensor-error markers. | `domain/spn` |
| 1 | `acquisition/reading_source` | port | public | 39 | data, availability [provisional] | Define the acquisition port interface that delivers the next available domain reading independent of the underlying CAN or simulated source. | `domain/reading` |
| 1 | `acquisition/simulated_reading_source` | specialist | public | 194 | data [provisional] | Replay a fixed sequence of CAN frames into deterministic domain readings with optional monotonic-clock pacing and looping for bench demos and testing. | `acquisition/j1939`, `acquisition/reading_source`, `domain/equipment`, `domain/reading`, `domain/sequence_generator`, `domain/timestamp` |
| 1 | `acquisition/socketcan_io` | specialist | private | 289 | data, security, availability [provisional] | Encapsulate Linux SocketCAN kernel plumbing (`CAN_RAW_FILTER`, non-blocking socket open/bind, `SO_TIMESTAMPNS`, and `recvmsg()` + `SCM_TIMESTAMPNS` frame extraction). | `acquisition/j1939`, `domain/timestamp`, `platform/posix_error` |
| 1 | `acquisition/socketcan_reading_source` | orchestrator | public | 252 | data, availability [provisional] | Orchestrate non-blocking SocketCAN telemetry acquisition by coordinating kernel socket I/O (`socketcan_io`), J1939 decoding (`j1939`), and per-equipment sequence numbering. | `acquisition/j1939`, `acquisition/reading_source`, `acquisition/socketcan_io`, `domain/equipment`, `domain/reading`, `domain/sequence_generator`, `domain/timestamp` |
| 1 | `serialization/reading_json` | specialist | public | 295 | data, security [provisional] | Serialize readings to the MQTT JSON payload and journal record wire formats and strictly parse journal records back into validated domain readings. | `domain/equipment`, `domain/reading`, `domain/spn`, `domain/timestamp`, `platform/number_scanning` |
| 2 | `queue/in_memory_reading_queue` | specialist | public | 82 | data [provisional] | Provide an in-memory FIFO implementation of `ReadingQueue` for deterministic unit testing and diskless bench execution. | `domain/reading`, `queue/reading_queue` |
| 2 | `queue/journal_file` | specialist | private | 224 | data, availability [provisional] | Provide low-level POSIX durability primitives for the append-only journal (exclusive sidecar lock, complete writes, directory/file fsync, tail truncation, and exception-safe atomic replacement). | `platform/posix_error` |
| 2 | `queue/journal_format` | specialist | private | 178 | data [provisional] | Encode and decode append-only journal lines (`P`, `A`, `S`) with CRC-32 framing and strict line-length bounds. | `domain/equipment`, `domain/reading`, `platform/crc32`, `platform/number_scanning`, `serialization/reading_json` |
| 2 | `queue/journal_reading_queue` | orchestrator | public | 406 | data, availability [provisional] | Orchestrate the durable append-only reading queue by coordinating wire-format encoding/decoding (`journal_format`) and POSIX durability primitives (`journal_file`). | `domain/equipment`, `domain/reading`, `platform/posix_error`, `queue/journal_file`, `queue/journal_format`, `queue/reading_queue`, `serialization/reading_json` |
| 2 | `queue/reading_queue` | port | public | 44 | data, availability [provisional] | Define the reading queue port interface separating peek from acknowledgement so pending telemetry is never dropped before uplink confirmation. | `domain/reading` |
| 2 | `uplink/mqtt_codec` | specialist | public | 372 | data, security [provisional] | Encode and decode the MQTT 3.1.1 publisher control packets (`CONNECT`, `CONNACK`, QoS 1 `PUBLISH`, `PUBACK`, `PINGREQ`, `PINGRESP`, `DISCONNECT`) and variable-length remaining-length varints strictly according to the protocol specification. | -- |
| 2 | `uplink/mqtt_reading_publisher` | orchestrator | public | 444 | data, security, availability [provisional] | Orchestrate the MQTT 3.1.1 QoS 1 publishing session by coordinating wire-format encoding (`mqtt_codec`), bounded TCP transport (`tcp_transport`), and exponential reconnect backoff (`reconnect_backoff`). | `domain/reading`, `serialization/reading_json`, `uplink/mqtt_codec`, `uplink/reading_publisher`, `uplink/reconnect_backoff`, `uplink/tcp_transport` |
| 2 | `uplink/reading_publisher` | port | public | 32 | data, availability [provisional] | Define the uplink port interface for attempting telemetry publication and reporting delivery confirmation without leaking transport exceptions to the collector. | `domain/reading` |
| 2 | `uplink/reconnect_backoff` | specialist | private | 85 | availability [provisional] | Compute exponential reconnect backoff delays with deterministic xorshift64 jitter to prevent hot reconnect loops without `<random>` nondeterminism. | -- |
| 2 | `uplink/tcp_transport` | specialist | private | 314 | security, availability [provisional] | Provide bounded non-blocking POSIX TCP connection and stream I/O with monotonic deadlines, numeric-IP fast path, and multi-candidate connect budget sharing. | `platform/posix_error`, `uplink/mqtt_codec` |
| 3 | `app/collector` | coordinator | public | 152 | data, availability [provisional] | Coordinate each collection cycle across the acquisition, queue, and uplink ports, enforcing persist-before-publish, ack-after-publish, and stop-on-failure ordering invariants. | `acquisition/reading_source`, `queue/reading_queue`, `uplink/reading_publisher` |
| 3 | `app/config` | specialist | public | 342 | availability, security [provisional] | Parse, validate, and document command-line configuration flags before any system resource is opened, accumulating all syntax and semantic errors together. | `domain/equipment`, `platform/number_scanning` |
| 4 | `apps/dauercollect` | composition root | entry | 243 | availability [provisional] | Assemble concrete acquisition, durable queue, and MQTT uplink adapters from parsed CLI configuration, run the collector main loop with signal-driven graceful shutdown, and map fatal startup errors to exit codes. | `acquisition/j1939`, `acquisition/reading_source`, `acquisition/simulated_reading_source`, `acquisition/socketcan_reading_source`, `app/collector`, `app/config`, `domain/equipment`, `domain/reading`, `domain/sequence_generator`, `platform/logging`, `platform/signal_handling`, `queue/journal_reading_queue`, `uplink/mqtt_reading_publisher` |

## 4. File-to-Unit Mapping

| Unit | Files | Orchestrated By |
|---|---|---|
| `domain/equipment` | `include/dauercollect/domain/equipment.hpp`, `src/domain/equipment.cpp` | domain/reading, domain/sequence_generator, acquisition, serialization, app |
| `domain/reading` | `include/dauercollect/domain/reading.hpp`, `src/domain/reading.cpp` | acquisition, queue, serialization, uplink, app |
| `domain/sequence_generator` | `include/dauercollect/domain/sequence_generator.hpp`, `src/domain/sequence_generator.cpp` | acquisition, app/collector |
| `domain/spn` | `include/dauercollect/domain/spn.hpp`, `src/domain/spn.cpp` | domain/reading, acquisition, serialization |
| `domain/timestamp` | `include/dauercollect/domain/timestamp.hpp`, `src/domain/timestamp.cpp` | domain/reading, serialization |
| `platform/crc32` | `include/dauercollect/platform/crc32.hpp`, `src/platform/crc32.cpp` | queue/journal_format |
| `platform/logging` | `include/dauercollect/platform/logging.hpp`, `src/platform/logging.cpp` | app/collector, apps/dauercollect |
| `platform/number_scanning` | `include/dauercollect/platform/number_scanning.hpp`, `src/platform/number_scanning.cpp` | serialization, queue/journal_format, app/config |
| `platform/posix_error` | `include/dauercollect/platform/posix_error.hpp` | acquisition, queue, uplink |
| `platform/signal_handling` | `include/dauercollect/platform/signal_handling.hpp`, `src/platform/signal_handling.cpp` | apps/dauercollect |
| `acquisition/j1939` | `include/dauercollect/acquisition/j1939.hpp`, `src/acquisition/j1939.cpp` | acquisition/socketcan_reading_source, acquisition/simulated_reading_source |
| `acquisition/reading_source` | `include/dauercollect/acquisition/reading_source.hpp` | app/collector |
| `acquisition/simulated_reading_source` | `include/dauercollect/acquisition/simulated_reading_source.hpp`, `src/acquisition/simulated_reading_source.cpp` | app/collector, apps/dauercollect |
| `acquisition/socketcan_io` | `src/acquisition/socketcan_io.cpp`, `src/acquisition/socketcan_io.hpp` | acquisition/socketcan_reading_source |
| `acquisition/socketcan_reading_source` | `include/dauercollect/acquisition/socketcan_reading_source.hpp`, `src/acquisition/socketcan_reading_source.cpp` | app/collector, apps/dauercollect |
| `serialization/reading_json` | `include/dauercollect/serialization/reading_json.hpp`, `src/serialization/reading_json.cpp` | queue, uplink |
| `queue/in_memory_reading_queue` | `include/dauercollect/queue/in_memory_reading_queue.hpp`, `src/queue/in_memory_reading_queue.cpp` | app/collector, tests |
| `queue/journal_file` | `src/queue/journal_file.cpp`, `src/queue/journal_file.hpp` | queue/journal_reading_queue |
| `queue/journal_format` | `src/queue/journal_format.cpp`, `src/queue/journal_format.hpp` | queue/journal_reading_queue |
| `queue/journal_reading_queue` | `include/dauercollect/queue/journal_reading_queue.hpp`, `src/queue/journal_reading_queue.cpp` | app/collector, apps/dauercollect |
| `queue/reading_queue` | `include/dauercollect/queue/reading_queue.hpp` | app/collector |
| `uplink/mqtt_codec` | `include/dauercollect/uplink/mqtt_codec.hpp`, `src/uplink/mqtt_codec.cpp` | uplink/mqtt_reading_publisher |
| `uplink/mqtt_reading_publisher` | `include/dauercollect/uplink/mqtt_reading_publisher.hpp`, `src/uplink/mqtt_reading_publisher.cpp` | app/collector, apps/dauercollect |
| `uplink/reading_publisher` | `include/dauercollect/uplink/reading_publisher.hpp` | app/collector |
| `uplink/reconnect_backoff` | `src/uplink/reconnect_backoff.cpp`, `src/uplink/reconnect_backoff.hpp` | uplink/mqtt_reading_publisher |
| `uplink/tcp_transport` | `src/uplink/tcp_transport.cpp`, `src/uplink/tcp_transport.hpp` | uplink/mqtt_reading_publisher |
| `app/collector` | `include/dauercollect/app/collector.hpp`, `src/app/collector.cpp` | apps/dauercollect |
| `app/config` | `include/dauercollect/app/config.hpp`, `src/app/config.cpp` | apps/dauercollect |
| `apps/dauercollect` | `apps/dauercollect.cpp` | process entry point |
