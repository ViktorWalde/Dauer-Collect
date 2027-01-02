# ADR-0001 -- DDS as Internal Event Bus

Status: **Accepted** as direction (owner decision, 2026-12-10). Implementation choice and
production rollout contingent on the M5 spike.

## Context

V1.0 is a single synchronous loop: acquisition, disk, and network on one thread. Diagnostics
show this allows the network to stall acquisition (D-03) and caps throughput by RTT (D-02).
The target architecture separates three components, each owning one unstable resource, and
needs an inter-component transport with typed contracts, backpressure, crash detection, and
hang detection.

## Decision

Components communicate via events over **DDS** (OMG Data Distribution Service), configured to
operate **strictly within the host**. DDS enters as an adapter behind a bus port; domain and
application code never depend on it.

Recommended implementation for the spike: **Eclipse Cyclone DDS** with its C++ binding
(`cyclonedds-cxx`, ISO/IEC C++ PSM). Reasons: compact C core, wide production adoption
(ROS 2), complete QoS support, optional shared-memory integration (iceoryx). Alternative
evaluated in the same spike: eProsima Fast DDS (Apache-2.0, richer feature set, heavier
footprint).

## Alternatives

| Alternative | Why not (for now) |
|---|---|
| Threads + in-memory queues, single process | Fixes D-02/D-03, but lacks fault isolation (P9) and cross-component liveliness; stays available as the `inproc` adapter for tests and single-process mode |
| Unix domain sockets with a custom protocol | Reimplements reliability, history, liveliness, and deadlines that DDS already specifies |
| Local MQTT (broker on host) | Adds another critical process (the broker) as a single point of failure; lacks deadline/liveliness QoS |
| ZeroMQ / nanomsg | Raw transport without typed contracts or declarative QoS; backpressure and liveliness become project code |

## Consequences

- **End of "zero external dependencies,"** which was a valued V1.0 property. The build gains a
  runtime dependency (DDS library) and a build-time dependency (matching IDL compiler). Pin
  version and hash; reproducible CI build; cross-compile for aarch64.
- **License**: the project does not yet declare a license. Cyclone DDS is dual-licensed
  EPL-2.0 or EDL-1.0 (BSD-3); Fast DDS is Apache-2.0. The project's license choice must
  account for this dependency.
- **Attack surface**: DDS advertises participants by default. Configuration restricts discovery
  to loopback, disables multicast, uses a dedicated domain, and is verified by a CI test
  proving isolation (F-44).
- **Target memory**: 512 MB on the Pi Zero 2 W. The spike measures RSS and CPU per process; if
  it exceeds the budget ([04](../04-architecture.md), section 8), this ADR returns to the
  table with measurements.
- **Testability preserved**: all component tests run over the deterministic `inproc` adapter.
  DDS appears only in integration tests.

## Verification

- M5 spike: three proof-of-concept processes exchanging the section 4.2 topics on target, with
  RSS, CPU, and latency measured under RNF-10 load;
- isolation test: discovery from another network namespace fails;
- liveliness test: killing one process triggers a liveliness event in peers within <= lease.
