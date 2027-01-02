# V1.0 Codebase Map

Linear reference guide: walks through the project from the first byte on the CAN bus to
the broker's acknowledgement, stating at every step **which file acts**, **which variable
carries the data**, and **who calls whom**. It does not replace [OVERVIEW.md](OVERVIEW.md)
(technical overview and design decisions), [ARCHITECTURE.md](ARCHITECTURE.md) (layers,
formats, and invariants), or [ARCHITECTURE_MAP.md](ARCHITECTURE_MAP.md) (auto-generated
file-by-file responsibility inventory and Mermaid dependency graphs); it serves as an
executable index between them when you need to locate a feature or trace a value across
layers.

Convention used here: `file:symbol` points to the exact location. All paths are relative
to the repository root.

---

## 1. The Path of a Reading, in One Pass

This is the backbone of the project. The rest of this document unpacks each of these seven
steps.

```mermaid
flowchart TD
    F["1. 8-byte CAN frame<br/>arrives on can0/vcan0"]
    D["2. 29-bit identifier becomes PGN<br/>bytes become SPN + raw value"]
    R["3. raw value becomes Reading<br/>gains equipment, timestamp, and sequence"]
    Q["4. Reading is written to journal<br/>with CRC, only then accepted in RAM"]
    P["5. oldest pending is read via peek()<br/>and published with QoS 1"]
    A["6. broker responds with PUBACK"]
    K["7. only now does queue write ack marker<br/>and remove the reading from pending"]

    F --> D --> R --> Q --> P --> A --> K
```

The pivot that organizes the entire design sits between steps 4 and 7: a reading **enters**
the queue before any network attempt, and **leaves** it only after broker confirmation. A
power loss between steps 5 and 7 replays the reading (a duplicate, which the consumer
deduplicates by `sequence`); reversing the order would turn the same crash into silent
loss.

| Step | File Acting | Symbol | Output |
|---|---|---|---|
| 1 | `src/acquisition/socketcan_io.cpp` | `detail::receive_can_frame()` | kernel `::can_frame` + `SCM_TIMESTAMPNS` -> `ReceivedCanFrame` |
| 2 | `src/acquisition/j1939.cpp` | `decode_header()`, `read_field()`, `decode_frame()` | `std::vector<DecodedSignal>` |
| 3 | `src/acquisition/socketcan_reading_source.cpp` | `fill_buffer()`, `next_reading()` | `domain::Reading` |
| 4 | `src/queue/journal_reading_queue.cpp`, `journal_format.cpp`, `journal_file.cpp` | `push()` -> `append_line()` -> `format_push_line()`, `write_all()`, `sync_file()` | `P <crc> <json>` line on disk |
| 5 | `src/uplink/mqtt_reading_publisher.cpp`, `mqtt_codec.cpp`, `tcp_transport.cpp` | `publish()` -> `encode_publish()`, `detail::send_all()` | PUBLISH packet on socket |
| 6 | `src/uplink/mqtt_reading_publisher.cpp`, `mqtt_codec.cpp` | `receive_packet()`, `decode_puback()` | confirmed packet identifier |
| 7 | `src/queue/journal_reading_queue.cpp`, `journal_format.cpp`, `journal_file.cpp` | `ack()` -> `append_line()` -> `format_ack_line()`, `write_all()`, `sync_file()` | `A` line on disk |

Coordinating steps 3 through 7 does not live in any of those files: it lives in
`src/app/collector.cpp:Collector::run_cycle`, which knows only the three ports.

---

## 2. The Three Ports and the Dependency Rule

The core (`domain/` and `app/`) does not include a single Linux, socket, file, or JSON
header. Everything unstable enters through one of these three interfaces:

| Port | File | Question It Answers | Implementations |
|---|---|---|---|
| `ReadingSource` | `include/dauercollect/acquisition/reading_source.hpp` | "is a reading available right now?" | `SocketCanReadingSource`, `SimulatedReadingSource` |
| `ReadingQueue` | `include/dauercollect/queue/reading_queue.hpp` | "what still needs to be published?" | `JournalReadingQueue`, `InMemoryReadingQueue` |
| `ReadingPublisher` | `include/dauercollect/uplink/reading_publisher.hpp` | "did delivery succeed?" | `MqttReadingPublisher` |

All three share the same shape: deleted copy and move operations (preventing slicing),
virtual destructor, `[[nodiscard]]` methods. All three return an *answer* rather than
throwing for expected runtime conditions: an idle source returns `std::nullopt`; an
offline broker returns `false`.

**What that rule buys:** the test for the most important scenario in the project -- broker
offline, queue growing, backlog draining in order when connectivity returns -- runs
entirely inside `tests/app_tests.cpp` with an in-memory queue and a fake publisher,
without starting a broker, opening a socket, or needing privileges.

---

## 3. File Map

Each public `.cpp` in `src/` implements the `.hpp` of the same name under
`include/dauercollect/`. Paths mirror namespaces: `include/dauercollect/uplink/x.hpp`
declares symbols in `dauercollect::uplink`. Complex adapters also keep **private
specialist** `.hpp/.cpp` pairs directly under `src/<layer>/` (in `detail` namespaces),
orchestrated by the public adapter class.

### Domain -- `domain/`

Depends on nothing outside the domain and the C++ standard library.

| File | Defines | Key Detail |
|---|---|---|
| `equipment.hpp/.cpp` | `Equipment` (fleet + id) | validates on construction with allowlist `[A-Za-z0-9._-]`; throws `std::invalid_argument` |
| `spn.hpp/.cpp` | `Spn` | strong wrapper over `uint32_t`; `constexpr`, zero runtime overhead |
| `reading.hpp/.cpp` | `Reading` | immutable; normalizes timestamp to `floor<milliseconds>` (`D-14`, RAM == disk); holds equipment, SPN, raw value, timestamp, and sequence |
| `timestamp.hpp/.cpp` | `Timestamp`, `format_iso8601_utc`, `parse_iso8601_utc` | exact round-trip; allocation-free, `std::locale`-independent parser (`N-05`); truncates downward, never rounds |
| `sequence_generator.hpp/.cpp` | `SequenceGenerator` | monotonic per-equipment counter; `observe()` raises watermark; `next()` throws `std::overflow_error` at `UINT64_MAX` (`N-07`) |

### Acquisition -- `acquisition/`

| File | Defines | Key Detail |
|---|---|---|
| `reading_source.hpp` | `ReadingSource` port | `next_reading()` and `has_pending_data()` (prevents sleeping while CAN frames remain queued, `N-03`) |
| `j1939.hpp/.cpp` | `CanFrame`, `J1939Header`, `DecodedSignal`, `SpnField`, `PgnDefinition`, `decode_header`, `read_field`, `decode_frame` | pure stateless decoding specialist, no sockets; `DecodedSignal` preserves `source_address` |
| `src/acquisition/socketcan_io.hpp/.cpp` | `detail::ReceivedCanFrame`, `ReceiveStatus`, `ReceiveResult`, `build_pgn_filters`, `enable_kernel_timestamps`, `open_and_bind_socket`, `receive_can_frame` | private specialist for Linux SocketCAN plumbing (`AF_CAN`/`CAN_RAW`, `CAN_RAW_FILTER`, `SO_TIMESTAMPNS`, `recvmsg()` + `SCM_TIMESTAMPNS`, `N-02`/`N-03`/`N-09`) |
| `socketcan_reading_source.hpp/.cpp` | `SocketCanReadingSource` | orchestrator coordinating `socketcan_io` + `j1939` + `SequenceGenerator`; separates decoded/ignored batch budgets (`N-03`), supports `source_address_filter` and `from_descriptor()` for deterministic tests |
| `simulated_reading_source.hpp/.cpp` | `SimulatedReadingSource` | fixed frames; timestamps come from `start + step * tick`, never `now()` |

### Queue -- `queue/`

| File | Defines | Key Detail |
|---|---|---|
| `reading_queue.hpp` | `ReadingQueue` port | separates `peek()` from `ack()` |
| `in_memory_reading_queue.hpp/.cpp` | `InMemoryReadingQueue` | `std::deque`; gives upper-layer tests a real implementation of the port |
| `src/queue/journal_format.hpp/.cpp` | `detail::push_marker`, `ack_marker`, `sequence_marker`, `max_journal_line_length`, `format_push_line`, `format_ack_line`, `format_sequence_line`, `parse_push_line`, `parse_sequence_line` | private specialist for append-only journal wire framing (`P`, `A`, `S`) with CRC-32 and the 8192-byte line cap (`N-06`) |
| `src/queue/journal_file.hpp/.cpp` | `detail::acquire_journal_lock`, `open_journal_file`, `write_all`, `sync_file`, `sync_directory`, `truncate_journal_tail`, `atomic_replace_journal` | private specialist for POSIX durability primitives: `.lock` sidecar (`D-09`), complete writes, file/dir `fsync`, truncation, and exception-safe atomic replacement |
| `journal_reading_queue.hpp/.cpp` | `JournalReadingQueue` | orchestrator coordinating `journal_format` + `journal_file` + in-memory `pending_` and `last_sequences_` (`D-01`); centerpiece of the project |

### Uplink -- `uplink/`

| File | Defines | Key Detail |
|---|---|---|
| `reading_publisher.hpp` | `ReadingPublisher` port | `publish()` returns `bool`, never throws |
| `mqtt_codec.hpp/.cpp` | `encode_connect`, `encode_publish`, `encode_pingreq`, `encode_disconnect`, `decode_connack`, `decode_puback`, `is_pingresp`, varint helpers | pure byte-level MQTT 3.1.1 specialist, no sockets; validates fixed-header flags (`N-09`) |
| `src/uplink/tcp_transport.hpp/.cpp` | `detail::max_incoming_remaining_length`, `TcpConnectResult`, `compute_candidate_deadline`, `connect_tcp`, `send_all`, `receive_exactly` | private specialist for bounded non-blocking POSIX TCP with numeric-IP fast path, per-candidate connect budget sharing (`N-04`), monotonic deadlines, and 16-byte incoming cap (`N-01`) |
| `src/uplink/reconnect_backoff.hpp/.cpp` | `detail::ReconnectBackoffConfig`, `next_reconnect_delay` | private specialist for exponential reconnect backoff with deterministic xorshift64 jitter (`N-08`) |
| `mqtt_reading_publisher.hpp/.cpp` | `MqttReadingPublisher` | orchestrator coordinating `mqtt_codec` + `tcp_transport` + `reconnect_backoff`: lazy self-healing connection, keep-alive, and bounded `disconnect()` (`N-09`) |

### Serialization -- `serialization/`

| File | Defines | Key Detail |
|---|---|---|
| `reading_json.hpp/.cpp` | `to_mqtt_payload`, `to_journal_record`, `parse_journal_record` | two distinct formats; the parser rejects everything this project does not emit |

### Platform -- `platform/`

| File | Defines | Key Detail |
|---|---|---|
| `logging.hpp/.cpp` | `log`, `log_error/warning/info/debug`, `set_debug_enabled` | `<N>` prefix that journald parses as syslog priority |
| `signal_handling.hpp/.cpp` | `install_shutdown_handlers`, `shutdown_requested`, `request_shutdown` | signal handler only sets a `volatile sig_atomic_t` |
| `crc32.hpp/.cpp` | `crc32` | `consteval` lookup table, polynomial `0xEDB88320` explicit in source |
| `number_scanning.hpp/.cpp` | `scan_unsigned`, `parse_fixed_hex`, `parse_exact<T>` | rejects signs, leading zeros, and overflow |
| `posix_error.hpp` | `is_would_block`, `format_posix_error` | portable `EAGAIN`/`EWOULDBLOCK` check without triggering `-Wlogical-op`, plus consistent POSIX errno formatting across adapters |

### Application and Composition

| File | Defines | Key Detail |
|---|---|---|
| `include/dauercollect/app/collector.hpp`, `src/app/collector.cpp` | `Collector`, `CycleReport` | the use case; knows only the three ports |
| `include/dauercollect/app/config.hpp`, `src/app/config.cpp` | `Config`, `SourceKind`, `parse_config`, `usage_text` | returns validation errors instead of throwing |
| `apps/dauercollect.cpp` | `main`, `run`, `make_source`, `restore_sequences`, `demonstration_frames` | **the only file that knows every concrete adapter type** |

That last line is what holds the architecture together: choosing which adapter to wire up
happens in a single place, and no layer beneath it knows an alternative exists.

### Outside C++ Source

| Path | Role |
|---|---|
| `CMakeLists.txt`, `cmake/Packaging.cmake` | build, warnings-as-errors, sanitizers, `format`/`check-format`/`tidy`/`gates` targets, `install()`, and CPack (`.deb`/`.tar.gz`) |
| `ci/run-local.sh`, `ci/jobs/`, `ci/image/` | CI and packaging (`package.sh`) jobs as scripts inside the pinned container image; identical entry point locally and in GitHub Actions |
| `ci/checks/` | architectural checks: `layers.py`, `architecture_graph.py` (generates/verifies `docs/ARCHITECTURE_MAP.md`), `compile_db.py` |
| `scripts/ci-local.sh` | wrapper for `ci/run-local.sh` preserving legacy job names |
| `CMakePresets.json` | presets `debug`, `debug-clang`, `debug-asan`, `debug-tidy`, `release`, `debug-hardened`, `debug-valgrind`, `coverage`, and workflows |
| `.clang-format`, `.clang-tidy`, `.clangd`, `.editorconfig` | style, static analysis, editor index |
| `.github/workflows/ci.yml` | `static`, then matrix (gcc, clang, release, arm64, asan, hardened, valgrind, coverage, mqtt) and `ci-ok` |
| `.github/workflows/nightly.yml`, `security.yml` | full matrix + flakiness hunt + packaging; CodeQL |
| `.github/workflows/release.yml` | continuous delivery (CD): validates SemVer tag on `main`, runs gates, packages `amd64`/`arm64`, smoke-tests artifacts + `SHA256SUMS`, publishes GitHub Release |
| `packaging/` | systemd unit (`dauercollect.service`), atomic install/upgrade (`install.sh`, `uninstall.sh`), and Debian maintainer scripts (`debian/postinst`, `debian/prerm`) |
| `scripts/vcan-demo.sh` | hardware-free bench: `setup`, `run`, `offline`, `teardown` |
| `scripts/mqtt-e2e-check.sh` | uplink check against an existing broker |
| `tests/support/` | custom harness, deterministic fixtures, temporary directory helper |
| `docs/engineering/` | engineering documentation suite (see [engineering/README.md](engineering/README.md)) |

---

## 4. Process Execution Sequence

Linear trace from the first symbol executed to shutdown. Everything lives in
`apps/dauercollect.cpp` unless noted otherwise.

### 4.1 Entry -- `main`

```text
main(argc, argv)
  |- if argc > 1 && argv != nullptr:       guards against argc == 0 via execve (N-09)
  |    std::span{argv, argc}.subspan(1)    converts raw argv to span once
  |- parse_config(arguments)               src/app/config.cpp
  |    |- --help  -> prints usage_text() to stdout, exits EXIT_SUCCESS
  |    |- error   -> prints message + usage_text() to stderr, exits EXIT_FAILURE
  |    +- ok      -> populated Config
  +- run(*parsed.config)  inside try/catch
       +- exception -> log_error(...) and EXIT_FAILURE
```

Raw pointer arithmetic on `argv` is confined to that single boundary; from `parse_config`
inward, only `std::string_view` exists.

### 4.2 Startup -- `run`

The startup order is deliberate. Each step relies on the ones before it:

```text
run(config)
  1. set_debug_enabled(config.debug)            enables <7> log level
  2. install_shutdown_handlers()                SIGINT/SIGTERM set flag; SIGPIPE ignored
  3. Equipment{config.fleet, config.equipment}  validates identity -- throws if invalid
  4. JournalReadingQueue{...}                   acquires .lock, opens file, syncs dir, replays disk
     +- discarded_on_open() > 0 -> log_warning with truncated byte count
  5. make_source(config, equipment)             selects SocketCAN or simulated source
  6. restore_sequences(queue, *sequences)       feeds recovered watermarks into generator (D-01)
  7. MqttReadingPublisher{...}                  stores options only; does not connect yet
  8. Collector{source, queue, publisher}        wires the three ports together
  9. log_info(...)                              startup summary with recovered backlog
 10. main cycle loop
 11. publisher.disconnect()
 12. log_info(...)                              shutdown summary with preserved backlog
```

**Step 6 is the least obvious and the easiest to break.** Without it, a restarted process
would emit sequence 1 again for fresh readings, and the consumer would drop them as
duplicates of previously received data -- data loss caused by the very mechanism built to
prevent loss. That is why `make_source` returns `SelectedSource`, carrying a pointer to
the adapter's `SequenceGenerator`: the `ReadingSource` port rightly hides that detail,
while the composition root needs it.

**Step 7 does not open a socket.** Connections are lazy: the first `publish()` with a
reading to deliver opens the connection. A collector that failed to start when the broker
was unreachable would be useless in the exact scenario it was built for.

### 4.3 The Loop

```text
for each cycle, while !shutdown_requested():
  |- if config.max_cycles > 0 && cycle >= max_cycles -> break
  |- report = collector.run_cycle(config.max_readings_per_cycle)
  |- uplink state transitions:
  |    went down -> log_warning (uplink unavailable; queue growing, backlog=N)
  |    came back -> log_info (uplink restored; backlog=N)
  |- log_debug (cycle, collected, published, backlog)
  +- if report.collected == 0 && report.published == 0 && !source->has_pending_data():
       |- publisher.keep_alive()          keeps the session alive on a quiet bus
       +- sleep_for(config.cycle_interval)
```

Three visible decisions in that block:

- **Log on state transitions, not every cycle.** A warning every 200 ms while the broker
  is down would flood the journal in minutes and bury the timestamp when connectivity
  returned, which is the one thing operators look for afterward.
- **Sleep only when the cycle did no work and the source has no pending data.** Sleeping
  with backlog to drain would delay recovery right after connectivity returns; sleeping
  while CAN frames remain queued (`has_pending_data()`, `N-03`) would risk silent drops in
  the kernel socket buffer.
- **Ping during idle cycles.** Idle cycles are exactly when the broker sees no traffic
  from us and starts counting down keep-alive; the call is cheap and sends a packet only
  when half the interval has elapsed.

### 4.4 The Cycle -- `Collector::run_cycle`

```text
run_cycle(max_readings)
  |- collect(max_readings)
  |    repeat up to max_readings or until source returns nullopt:
  |      source_->next_reading()  ->  queue_->push(reading)
  |
  +- flush(max_readings)
       repeat up to max_readings or until queue is empty:
         pending = queue_->peek()
         if !publisher_->publish(pending):
             report.uplink_failed = true
             STOP cycle                  <-- never skip to the next reading
         queue_->ack(pending)
       report.backlog = queue_->depth()
```

**Stopping on the first failure is a rule, not an optimization.** Continuing to later
readings would deliver out of order and, with an offline broker, spend a network timeout
on every queued reading per cycle. Stopping preserves per-equipment order and turns
network outages into a growing queue -- the documented behavior.

**`collect` always runs before `flush`.** New readings hit disk before any network attempt
and never sit solely in memory waiting on the uplink.

---

## 5. Who Calls Whom

Real call graph by symbol. Reading top to bottom traces the runtime flow; reading any
single row tells you exactly where to look.

| Caller | Callee | Purpose |
|---|---|---|
| `main` | `app::parse_config` | translate CLI arguments into `Config` |
| `main` | `run` | execute with validated configuration |
| `run` | `platform::set_debug_enabled`, `install_shutdown_handlers` | configure logging and signals before opening resources |
| `run` | `domain::Equipment` (ctor) | validate identity before anything else |
| `run` | `JournalReadingQueue` (ctor) | lock, open, sync directory, and replay pending queue |
| `run` | `make_source` | choose the acquisition adapter |
| `make_source` | `SocketCanReadingSource` or `SimulatedReadingSource` | sole point knowing concrete source types |
| `make_source` | `demonstration_frames` | frames for simulated source |
| `run` | `restore_sequences` | wire recovered disk watermarks to sequence generator |
| `restore_sequences` | `queue.last_sequences()`, `sequences.observe()` | raise watermark even when queue drained empty (`D-01`) |
| `run` | `MqttReadingPublisher` (ctor) | store uplink options |
| `run` | `Collector::run_cycle` | one collect + flush cycle |
| `run` | `publisher.keep_alive()`, `publisher.last_error()`, `publisher.disconnect()` | maintain and cleanly close MQTT session |
| `Collector::collect` | `ReadingSource::next_reading`, `ReadingQueue::push` | source -> durable queue |
| `Collector::flush` | `ReadingQueue::peek`, `ReadingPublisher::publish`, `ReadingQueue::ack`, `ReadingQueue::depth` | queue -> broker -> queue |
| `SocketCanReadingSource` (ctor) | `detail::open_and_bind_socket`, `detail::enable_kernel_timestamps` | open non-blocking CAN socket, install `CAN_RAW_FILTER` and `SO_TIMESTAMPNS` |
| `SocketCanReadingSource::next_reading` | `fill_buffer`, `SequenceGenerator::next` | frames -> signals -> `Reading` |
| `SocketCanReadingSource::fill_buffer` | `detail::receive_can_frame`, `decode_header`, `decode_frame` | `recvmsg()` (`SCM_TIMESTAMPNS`) -> `TimestampedSignal` |
| `detail::receive_can_frame` | `::recvmsg`, `platform::is_would_block`, `platform::format_posix_error` | non-blocking frame read with kernel timestamp (`N-02`) |
| `SimulatedReadingSource::next_reading` | `advance`, `decode_frame`, `SequenceGenerator::next` | fixed frame list -> `Reading` |
| `acquisition::decode_frame` | `decode_header`, `find_pgn_definition`, `read_field` | CAN ID + bytes -> SPN and raw value |
| `JournalReadingQueue` (ctor) | `detail::acquire_journal_lock`, `detail::open_journal_file`, `detail::sync_directory`, `replay` | `.lock` exclusivity (`D-09`), directory durability, replay |
| `JournalReadingQueue::push` | `to_journal_record`, `append_line`, `record_sequence` | persist to disk before accepting in RAM |
| `JournalReadingQueue::ack` | `append_line`, `compact` | append `A` marker and compact at threshold |
| `JournalReadingQueue::replay` | `detail::parse_push_line`, `detail::parse_sequence_line`, `detail::truncate_journal_tail`, `compact` | disk -> `pending_` and `last_sequences_` |
| `JournalReadingQueue::compact` | `detail::atomic_replace_journal`, `detail::format_sequence_line`, `detail::format_push_line`, `detail::write_all` | atomic rewrite preserving `S` watermarks (`D-01`) |
| `JournalReadingQueue::append_line` | `detail::format_push_line` / `detail::format_ack_line`, `detail::write_all`, `detail::sync_file` | one complete, durable journal line |
| `detail::format_*` / `detail::parse_*` | `platform::crc32`, `platform::parse_fixed_hex`, `serialization::parse_journal_record` | per-line integrity verified before JSON parse |
| `parse_journal_record` | `scan_unsigned`, `parse_iso8601_utc`, `Equipment`, `Spn`, `Reading` | journal text -> domain object |
| `MqttReadingPublisher::publish` | `ensure_connected`, `to_mqtt_payload`, `encode_publish`, `detail::send_all`, `receive_packet`, `decode_puback` | QoS 1 confirmed delivery |
| `MqttReadingPublisher::ensure_connected` | `open_connection`, `detail::next_reconnect_delay` | lazy connect with jittered exponential backoff (`N-08`) |
| `MqttReadingPublisher::open_connection` | `detail::connect_tcp`, `encode_connect`, `detail::send_all`, `receive_packet`, `decode_connack` | bounded TCP + MQTT handshake |
| `MqttReadingPublisher::keep_alive` | `encode_pingreq`, `detail::send_all`, `receive_packet`, `is_pingresp` | keep session alive when idle |
| `MqttReadingPublisher::disconnect` | `encode_disconnect`, `detail::send_all` | bounded best-effort DISCONNECT (`N-09`) |
| `detail::connect_tcp` | `::getaddrinfo`, `detail::compute_candidate_deadline`, `::connect`, `::poll` | multi-candidate connect sharing global deadline (`N-04`) |
| `receive_packet` | `detail::receive_exactly`, `decode_remaining_length` | bounded incoming MQTT packet read (16 B cap, `N-01`) |
| `Reading::mqtt_topic` | `Equipment::topic_name` | `dauer/` + `fleet/id` |
| `app::parse_config` | `platform::parse_exact`, `takes_value` | type-bounded numbers; option name validated before value |

**Nobody calls backward.** `domain/` never calls `queue/`, `queue/` never calls `uplink/`,
and none of those three call `app/`. Dependency arrows always point inward or sideways
within a layer's private specialists.

---

## 6. State That Survives Across Calls

Every stateful member variable, who writes it, and who reads it. Consult this table
whenever behavior appears to have an invisible cause.

### `JournalReadingQueue` -- `include/dauercollect/queue/journal_reading_queue.hpp`

| Member | Type | Written By | Read By | Meaning |
|---|---|---|---|---|
| `options_` | `Options` | ctor | all methods | file path, compaction threshold, `sync_on_write` |
| `lock_descriptor_` | `int` | ctor, dtor | -- | fd of `<journal>.lock` held via `flock(LOCK_EX \| LOCK_NB)` (`D-09`) |
| `descriptor_` | `int` | ctor, `compact`, dtor | `append_line`, `replay` | open append-mode fd (`O_APPEND`); `-1` when closed |
| `pending_` | `deque<Reading>` | `push`, `ack`, `replay` | `peek`, `depth`, `recovered`, `compact` | **the live queue**; mirrors on-disk state |
| `last_sequences_` | `map<Equipment, Sequence>` | `push`, `replay` | `last_sequences()`, `compact` | highest known sequence per equipment; persisted via `S` lines even when empty (`D-01`) |
| `acks_since_compaction_` | `size_t` | `ack`, `compact` | `ack` | triggers compaction at threshold |
| `discarded_on_open_` | `size_t` | `replay` | `discarded_on_open()`, `run` | **bytes** truncated from the tail, not records |

Full `Options`: `path` (the journal file; parent directory must exist and be readable so
it can be `fsync`ed), `compaction_threshold` (default 1024 `ack` markers), `sync_on_write`
(default on -- what makes "accepted" mean "survives power loss").

### `MqttReadingPublisher` -- `include/dauercollect/uplink/mqtt_reading_publisher.hpp`

| Member | Type | Written By | Read By | Meaning |
|---|---|---|---|---|
| `options_` | `Options` | ctor | all methods | host, port, credentials, timeouts, keep-alive, backoff config |
| `descriptor_` | `int` | `open_connection`, `fail`, `disconnect` | `is_connected`, `publish`, `keep_alive` | TCP socket fd; `-1` when disconnected |
| `packet_identifier_` | `uint16_t` | `next_packet_identifier` | `publish` | `1..65535`, skipping reserved `0` |
| `last_error_` | `string` | `fail`, `open_connection`, `publish`, `keep_alive` | `last_error()`, main loop log | reason for the last failure |
| `last_activity_` | `steady_clock::time_point` | `open_connection`, `publish`, `keep_alive` | `keep_alive` | monotonic timestamp of last traffic on this connection |
| `consecutive_connect_failures_` | `size_t` | `ensure_connected` | `ensure_connected` | consecutive failed attempts driving exponential backoff (`N-08`) |
| `next_connect_attempt_` | `steady_clock::time_point` | `ensure_connected` | `ensure_connected` | earliest monotonic instant for the next reconnect attempt |
| `jitter_state_` | `uint64_t` | `detail::next_reconnect_delay` | `ensure_connected` | deterministic xorshift64 PRNG state for reconnect jitter |

`last_activity_` intentionally uses `steady_clock` rather than `system_clock`: a wall-clock
jump (NTP adjustment, timezone change) must neither fire pings early nor delay them past
the broker's timeout.

### `SocketCanReadingSource` -- `include/dauercollect/acquisition/socketcan_reading_source.hpp`

| Member | Written By | Meaning |
|---|---|---|
| `descriptor_` | ctor, dtor | non-blocking `AF_CAN` socket fd |
| `sequences_` | `next_reading` | sequence generator; exposed via `sequences()` for replay restoration |
| `ready_` | `fill_buffer`, `next_reading` | decoded signals paired with reception timestamps, waiting to become `Reading`s |
| `ignored_frames_` | `fill_buffer` | frames whose PGN is unsupported or rejected by `source_address_filter` |
| `socket_has_pending_` | `fill_buffer` | `true` when the batch cap stopped reading before `EAGAIN` (`N-03`) |

`ignored_frames()` is a field diagnostic: a high count with zero readings means the bus is
alive and the PGN table is incomplete -- a very different problem from a disconnected
cable.

### `SimulatedReadingSource`

| Member | Meaning |
|---|---|
| `frame_index_` | current frame index in the list |
| `tick_` | frames emitted **since start**, never reset when the list wraps |
| `signal_index_` | current signal within the current frame |
| `current_signals_` | decoded signals of the current frame |
| `release_at_` | monotonic instant when the current frame may be released when `paced` |
| `exhausted_` | permanent end-of-source flag |

`tick_` is separate from `frame_index_` because with `repeat` enabled, computing timestamps
from `frame_index_` would repeat timestamps on the second pass and publish new readings
with stale timestamps.

### Global State

Only two, both justified:

| Location | Symbol | Why Global |
|---|---|---|
| `src/platform/signal_handling.cpp` | `volatile sig_atomic_t shutdown_flag` | the only type the standard guarantees is safe to write from a signal handler; a function-local static would require a function call inside the handler, which is not async-signal-safe |
| `src/platform/logging.cpp` | `debug_flag()` (function-local static) | initialized on first call and reachable only by the two functions in that file |

### `SequenceGenerator`

A single member, `last_by_equipment_` (`std::map<Equipment, Reading::Sequence>`), and
three operations touching it: `next()` pre-increments (first sequence is 1, leaving 0 for
"never issued", throwing `std::overflow_error` at `UINT64_MAX`), `observe()` takes the
maximum (reordered replay can never push the counter backward), and `last_issued()` reads
it.

---

## 7. Wire and Disk Formats

### 7.1 29-Bit CAN Identifier -> PGN

```text
 28..26   25    24    23..16      15..8      7..0
priority  EDP   DP   PDU Format  PDU Spec  Source Address
```

`PGN = (EDP << 17) | (DP << 16) | (PF << 8) | PS`, with **one exception**: when `PF < 240`
the frame is peer-to-peer (PDU1) and `PS` is the **destination address**, not part of the
PGN. Including the destination would make every node pair look like a distinct parameter
group and break lookup.

Implemented in `src/acquisition/j1939.cpp:decode_header`.

### 7.2 PGNs Supported in V1.0

All broadcast (PDU2) with byte-aligned SPNs, avoiding bit-level extraction complexity until
a real PGN demands it.

| PGN | Name | SPN | Offset | Bytes | Parameter |
|---|---|---|---|---|---|
| 61444 | EEC1 | 513 | 2 | 1 | actual engine torque |
| 61444 | EEC1 | 190 | 3 | 2 | engine speed |
| 65262 | ET1 | 110 | 0 | 1 | engine coolant temperature |
| 65262 | ET1 | 174 | 1 | 1 | fuel temperature |
| 65263 | EFL/P1 | 98 | 2 | 1 | engine oil level |
| 65263 | EFL/P1 | 100 | 3 | 1 | engine oil pressure |
| 65266 | LFE | 183 | 0 | 2 | fuel rate |
| 65276 | DD | 96 | 1 | 1 | fuel level |

Multibyte fields are read in **little-endian** order. A most significant byte of `0xFF`
means "not available" and `0xFE` means "error"; both are discarded rather than emitted as
measurements -- publishing those sentinel bytes would report 255 degrees every time a
sensor is missing.

**Values stay raw.** SPN 190 with `raw_value` 12000 corresponds to 1500 rpm at
0.125 rpm/bit, but scaling belongs to the consumer. Scaling here would discard raw
precision irreversibly.

### 7.3 Journal

Append-only text file, one line per operation:

```text
P 3fa8c1d2 {"fleet":"fazenda-norte","equipment":"colheitadeira-01","spn":190,"raw_value":12000,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42}
A
S 9b1c2d3e fazenda-norte colheitadeira-01 42
```

| Element | Rule |
|---|---|
| `P` | enqueue; followed by space, 8 lowercase hex CRC-32 digits, space, JSON record |
| `A` | confirms the oldest pending reading was delivered; single-character line |
| `S` | per-equipment watermark (`S <crc> <fleet> <equipment> <seq>`), written on compaction to preserve sequences even when the queue is empty (`D-01`) |
| CRC | computed over the body after the hex checksum (`<json>` in `P`, `<fleet> <equipment> <seq>` in `S`), verified **before** parsing |
| bound | every line is capped at 8192 bytes during replay (`N-06`); overflow truncates the tail |
| order | positional; `A` does not name a reading because `peek()` always returns the head |

The journal JSON record includes `fleet` and `equipment`, which the MQTT payload omits: on
disk there is no topic, and without those fields a restarted process would not know where
to publish recovered readings.

`parse_journal_record` is a dedicated reader for this project's own format, not a
general-purpose JSON parser. It accepts whitespace and arbitrary key order; it **rejects**
escapes, nested objects/arrays, fractional numbers, leading zeros, signs, duplicate keys,
unknown keys, and missing keys. A malformed record on disk is corrupted storage, not a
programming error: the parser returns `std::nullopt` and lets the queue decide.

### 7.4 MQTT Contract

```text
topic:    dauer/{fleet}/{equipment}
payload:  {"spn":190,"raw_value":12000,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42}
QoS:      1
RETAIN:   false
```

Identity appears **only** in the topic. Repeating it in the body would create two sources
of truth that could drift apart. `RETAIN` is disabled because retained telemetry turns old
readings into stale data served as live.

Timestamps are ISO 8601 UTC with exactly three millisecond digits, truncated downward --
the formatted instant is never later than the acquisition instant.

### 7.5 Implemented MQTT Packets

A collector only publishes: it does not subscribe to topics or receive application
messages. That reduces the protocol surface to:

| Packet | Codec Function | Direction |
|---|---|---|
| CONNECT | `encode_connect` | send |
| CONNACK | `decode_connack` | receive |
| PUBLISH | `encode_publish` | send |
| PUBACK | `decode_puback` | receive |
| PINGREQ | `encode_pingreq` | send |
| PINGRESP | `is_pingresp` | receive |
| DISCONNECT | `encode_disconnect` | send |

Remaining length is a 7-bit-per-byte varint of up to four bytes (268,435,455). Getting
that encoding wrong is the classic failure mode of a hand-written MQTT client that passes
tests and breaks in the field: small payloads fit in one byte and hide bugs until the
first message exceeds 127 bytes. `tests/uplink_tests.cpp` covers all nine boundary values.

---

## 8. Features, One by One

### 8.1 SocketCAN Acquisition

Opens a **non-blocking** `AF_CAN`/`CAN_RAW` socket via `detail::open_and_bind_socket`,
installs `CAN_RAW_FILTER` entries for supported PGNs (optionally constrained by
`source_address_filter`, `N-03`), enables `SO_TIMESTAMPNS` (`N-02`), and binds to the
named interface. Non-blocking is required because the port promises "the next reading, *if
any*": a blocking read would prevent the main loop from draining the queue while the bus
is quiet.

A missing interface throws `std::runtime_error` on construction, and an empty or
over-long interface name (`>= IFNAMSIZ`, `N-09`) throws `std::invalid_argument` -- without
a bus there is nothing to collect, and continuing silently would yield a collector that
never collects and never complains.

Non-extended, error, and RTR frames are discarded: J1939 uses 29-bit extended identifiers
exclusively, and any standard 11-bit frame on the same bus belongs to another protocol.

`frames_per_batch` (default: `--max-readings`) limits how many **decoded** frames one
buffer refill reads from the socket, with a separate cap for ignored frames (`N-03`).
Counting decoded frames separately ensures an `EINTR` or a burst of unsupported PGNs does
not exhaust the batch budget and put the main loop to sleep while valid frames are still
queued (`socket_has_pending_` keeps `has_pending_data()` true).

### 8.2 Simulated Acquisition

Replays a fixed list of frames with no CAN bus at all. No wall clock and no randomness:
each reading's timestamp comes from `start + step * tick`, never `now()`. A test that
depended on the host clock would flake occasionally, and flaky tests train developers to
ignore real failures.

Two options adjust its behavior:

- `repeat`: restarts from the beginning of the frame list instead of exhausting.
- `paced`: paces output by `step` measured on `steady_clock`. Disabled in tests; enabled
  in the binary, because an unpaced source produces faster than the uplink drains and the
  backlog never reaches zero -- the opposite of a real bus.

The constructor checks once whether the frame list yields any decodable signal. With
`repeat` enabled, a list yielding zero signals would spin forever; checking at
construction guarantees `next_reading` can never hang.

### 8.3 Durable Queue

Six mechanisms, each closing a distinct failure mode:

| Mechanism | Failure Mode Covered |
|---|---|
| append-only (`O_APPEND`) | mid-write crash leaves the file truncated, never internally inconsistent |
| per-record and per-watermark CRC-32 | half-written SD/eMMC sector that returns valid JSON with altered content |
| truncating recovery with 8192-byte line bound (`N-06`) | broken tail that would block every future open, or garbage without newlines causing OOM |
| atomic, exception-safe compaction (`fsync` + `rename` + dir `fsync`, reopening before closing old fd) | crash or I/O error mid-rewrite |
| `S` sequence watermarks written on compaction (`D-01`) | restarting after draining the queue resetting sequence numbers back to 1 |
| `.lock` sidecar via `flock(LOCK_EX \| LOCK_NB)` (`D-09`) | two collector instances interleaving lines in the same journal |

Added to those are the two durability `fsync`s: **one per record** (`sync_on_write`,
making "reading accepted" mean "survives power loss", not just "reached the page cache")
and **one on the parent directory on open** (a newly created directory entry lives in
cache; without syncing it, a power outage right after the first `push` could lose the
journal filename itself).

Recovery is idempotent: the invalid tail is truncated with `ftruncate`, so a second open
finds no leftover corruption. `discarded_on_open()` reports how many **bytes** were
truncated, and the main loop logs it as `log_warning` -- exactly the kind of event that
must surface in logs rather than being absorbed silently.

On open, if any `ack` markers were replayed, the file is compacted immediately: already
applied markers are dead weight, and without cleanup repeated restarts would carry the
entire history forever. A journal containing only pending records is already minimal and
is not rewritten.

`ack` confirms **only the head, and only if it matches the given reading**. An
out-of-order `ack` is ignored rather than popping the head: popping the wrong reading
would lose an accepted reading, which is the one error this project treats as
unacceptable.

### 8.4 MQTT Uplink

Custom client over a POSIX TCP socket, with zero third-party libraries. The rule governing
the entire class: **`publish` never throws.** The port promises `false` on delivery
failure, and the collector relies on that to turn an unreachable broker into a growing
queue. An exception escaping here would kill the process in the exact failure scenario it
was designed to survive.

| Behavior | Mechanism |
|---|---|
| lazy connection | `publish` connects when needed; `keep_alive` never opens a connection |
| self-healing | any socket/protocol error closes the socket so the next attempt reconnects |
| per-operation deadline | `poll` over the entire remaining deadline (clamped to `INT_MAX`), not per-call `SO_RCVTIMEO` |
| incoming packet cap (`N-01`) | rejects `remaining_length > 16` before allocating the receive buffer (prevents remote OOM) |
| all candidate addresses (`N-04`) | iterates `getaddrinfo` (using `AI_NUMERICHOST \| AI_NUMERICSERV` fast path for numeric IPs), splitting `connect_timeout` across remaining candidates |
| jittered exponential backoff (`N-08`) | spaces reconnect attempts via `detail::next_reconnect_delay` (xorshift64 jitter) to avoid hot loops under `ECONNREFUSED` |
| non-blocking `connect` | an unroutable host would otherwise stall for the ~2-minute kernel TCP timeout |
| `MSG_NOSIGNAL` + ignored `SIGPIPE` | writing to a closed peer returns an error instead of terminating the process |
| strict PUBACK check (`N-09`) | accepts only *this* packet's identifier, with reserved fixed-header flags `0000` validated |
| keep-alive (`N-09`) | `PINGREQ` at half the advertised CONNECT interval (computed in milliseconds) |
| bounded disconnect (`N-09`) | `disconnect()` caps `DISCONNECT` send to `min(operation_timeout, 250ms)` |

Two of those deserve an explicit rationale:

**Per-operation deadline, not per-syscall timeout.** With a per-call timeout, a malicious
or stalled broker trickling one byte at a time would renew the timer indefinitely and the
operation would never finish.

**PUBACK matched by packet identifier.** Accepting any PUBACK would acknowledge one
reading based on another's delivery, causing the queue to drop data the broker never
received.

`clean_session` is enabled: durability lives in the local on-disk queue, not in broker
session state. Relying on the broker to retain session state for us would create a second
source of truth for data the local queue already guarantees.

### 8.5 Logging, Signals, and Service

Logs go to **stderr** with a `<N>` priority prefix. Under systemd, stderr flows straight
into the journal with rotation, timestamps, and size limits already handled; a custom log
file would reinvent all of that worse. The prefix is the convention journald parses for
syslog priority, so `journalctl -u dauercollect -p warning` works with no logging library.

| Level | Prefix | Used For |
|---|---|---|
| Error | `<3>` | fatal initialization failure |
| Warning | `<4>` | uplink went down; invalid trailing bytes truncated on journal open |
| Info | `<6>` | startup, shutdown, uplink restored |
| Debug | `<7>` | per-cycle summary; only with `--debug` |

The signal handler **only sets a flag**. That is the only safe action inside a signal
handler: allocating memory, writing to streams, or touching files inside a handler can
interrupt `malloc` mid-operation and deadlock the process. Actual shutdown is performed by
the main loop checking `shutdown_requested()` between cycles. `SA_RESTART` is deliberately
omitted so signals interrupt a `poll` wait immediately rather than waiting for the next
timeout.

The systemd unit in `packaging/dauercollect.service` sets `Restart=always` (nobody is
watching a stopped daemon in the field, and the durable queue makes restarts safe),
`StateDirectory`, `DynamicUser`, `ProtectSystem=strict`,
`SystemCallFilter=@system-service`, and
`RestrictAddressFamilies=AF_CAN AF_INET AF_INET6 AF_UNIX` -- `AF_CAN` is mandatory and is
not in the usual set; without it socket creation fails.

---

## 9. Configuration: From Flag to Consumer

Every option, the `Config` field it populates, and what actually consumes it. Every field
has a working default: running with no flags starts a functional collector with the
simulated source.

| Flag | Field | Default | Consumer |
|---|---|---|---|
| `--source` | `source` | `simulated` | `make_source` |
| `--can-interface` | `can_interface` | `vcan0` | `SocketCanReadingSource::Options::interface_name` |
| `--fleet` | `fleet` | `fazenda-norte` | `Equipment` -> MQTT topic and journal record |
| `--equipment` | `equipment` | `colheitadeira-01` | same |
| `--journal` | `journal_path` | `dauercollect.journal` | `JournalReadingQueue::Options::path` |
| `--no-sync` | `sync_on_write` | enabled | `JournalReadingQueue::Options::sync_on_write` |
| `--broker-host` | `broker_host` | `127.0.0.1` | `MqttReadingPublisher::Options::host` |
| `--broker-port` | `broker_port` | `1883` | `Options::port` |
| `--client-id` | `client_id` | `dauercollect` | `Options::client_id` |
| `--username` | `username` | empty | `Options::username` |
| `--password` | `password` | empty | `Options::password` |
| `--cycle-interval-ms` | `cycle_interval` | `200` | `sleep_for` on idle cycle |
| `--max-readings` | `max_readings_per_cycle` | `256` | **two consumers**: `Collector::collect`/`flush` and `frames_per_batch` |
| `--max-cycles` | `max_cycles` | `0` (unlimited) | main loop stop condition |
| `--debug` | `debug` | disabled | `platform::set_debug_enabled` |
| `--help` | -- | -- | prints `usage_text()` and exits with success |

Three validation rules worth recording:

- **Type-exact bounds, not 64-bit truncation.** `--broker-port 70000` is rejected rather
  than truncated to `4464`. `parse_exact<Integer>` checks against
  `std::numeric_limits<Integer>::max()`.
- **Option name validated before value.** An unknown option is reported as unknown even
  when it appears at the end of the command line, instead of saying "requires a value" --
  the two mistakes look similar on the command line and completely different to the person
  reading the error.
- **Errors returned, not thrown.** Invalid flags are user errors, and the helpful response
  is an accumulated error message plus usage text.

---

## 10. Build, Tests, and Gates

Zero external dependencies: the build downloads nothing. Requirements are CMake 3.25+,
Ninja, a C++23 compiler, and -- for the static gates -- clang-format and clang-tidy 19+.

| Command | Action |
|---|---|
| `cmake --workflow --preset debug` | configure, build, and test |
| `cmake --workflow --preset debug-clang` | same under clang, catching compiler divergence |
| `cmake --workflow --preset debug-asan` | AddressSanitizer + UndefinedBehaviorSanitizer |
| `cmake --workflow --preset release` | `-O3 -DNDEBUG`, same warnings as errors |
| `cmake --workflow --preset gates` | build, tests, and both static gates |
| `cmake --workflow --preset debug-hardened` | libstdc++ debug mode, FORTIFY, hardened stack |
| `cmake --workflow --preset debug-valgrind` | every test under Valgrind memcheck |
| `cmake --workflow --preset coverage` | instrumented build; report generated by `ci/jobs/coverage.sh` |
| `ctest --preset debug -L unit` | unit suites only |
| `ctest --preset debug -L integration` | crash-safety test only |
| `ci/run-local.sh pr` | exact PR check set in the pinned CI container image |
| `ci/run-local.sh package` | Release build + tests + `.deb`/`.tar.gz` + smoke test + `SHA256SUMS` |

`ci/run-local.sh` exists because CI runs on Ubuntu 24.04's GCC 14 and clang 18 while a
developer workstation rarely matches that exact environment. Jobs live in `ci/jobs/` and
run in the image defined under `ci/image/`; GitHub Actions invokes the same script, so
there is no duplicate job definition that can drift out of sync.

### Test Suites

| Suite | File | Labels | Coverage |
|---|---|---|---|
| `domain_tests` | `tests/domain_tests.cpp` | `unit;domain` | identity, sequence monotonicity/overflow, millisecond normalization, timestamp round-trip |
| `serialization_tests` | `tests/serialization_tests.cpp` | `unit;serialization` | both JSON formats and strict parser rejections |
| `queue_tests` | `tests/queue_tests.cpp` | `unit;queue` | shared contract for both queues, CRC, truncation, line cap, compaction, `S` watermarks, `.lock` exclusivity |
| `acquisition_tests` | `tests/acquisition_tests.cpp` | `unit;acquisition` | PGN, PDU1 vs PDU2, little-endian, 0xFF/0xFE sentinels, `CAN_RAW_FILTER`, `SO_TIMESTAMPNS`, SA filter, batch budgets |
| `uplink_tests` | `tests/uplink_tests.cpp` | `unit;uplink` | MQTT packets byte by byte, varint boundaries, incoming cap, candidate deadlines, jittered backoff |
| `app_tests` | `tests/app_tests.cpp` | `unit;app` | full collect/flush cycle including offline broker; CLI config parsing and cross-field validation |
| `crash_safety_tests` | `tests/crash_safety_tests.cpp` | `integration;durability` | in-flight `SIGKILL` at four different points |

The shared queue contract is written once and executed against both implementations: that
prevents the in-memory and durable queues from silently diverging, which would invalidate
using the in-memory queue as a substitute in higher-layer tests.

`crash_safety_tests` spawns a child process that writes to the journal and notifies the
parent after every confirmed `push`, kills it with `SIGKILL` after 3, 17, 41, and 96
confirmations, reopens the file, and verifies that **every confirmed reading comes back
from disk, in order, with identical content**. Varying the kill point matters: a single
fixed point could pass by luck. This proves durability against *process* crashes; `fsync`
extends the guarantee to power loss, which no software test can simulate.

### Why the Gates Actually Reject Bad Code

- `-Werror` combined with `-Wconversion`, `-Wsign-conversion`, `-Wold-style-cast`,
  `-Wnull-dereference`, `-Wnon-virtual-dtor`, and more.
- `clang-tidy` with `WarningsAsErrors: '*'` and `HeaderFilterRegex` matching absolute
  paths -- anchoring at `^include/` would silently drop every warning inside headers.
- Sanitizers with `-fno-sanitize-recover=all`, because by default UBSan prints a warning
  and exits 0, making CTest report PASS.
- Version-pinned `clang-format` and `clang-tidy` in CI, preventing the same file from
  passing on one machine and failing on another.

### Hardware-Free Bench

```bash
sudo scripts/vcan-demo.sh setup   # creates vcan0, once per boot
scripts/vcan-demo.sh run          # containerized broker, real J1939 frames, live collection
scripts/vcan-demo.sh offline      # broker goes down mid-run; backlog drains on return
scripts/mqtt-e2e-check.sh 127.0.0.1 1883   # uplink only, against an existing broker
```

---

## 11. Invariants and What Upholds Them

Every project invariant and the concrete mechanism enforcing it. Breaking any of these is
a regression, not an implementation choice.

| # | Invariant | Enforced By |
|---|---|---|
| 1 | An accepted reading must never disappear silently | `push` writes and `fsync`s **before** inserting into `pending_` |
| 2 | The durable queue is the source of truth for what remains to be published | `flush` always reads from `peek()`, never from a parallel buffer |
| 3 | `ack` happens only after publication confirmation | `Collector::flush` calls `ack` only after `publish` returns `true` |
| 4 | Offline broker grows the queue and never crashes the process | `publish` never throws; failure stops the cycle and the loop continues |
| 5 | Per-equipment sequence never moves backward, even after restart | `JournalReadingQueue` persists `S` watermarks (`D-01`) and `restore_sequences` feeds `observe()` before accepting new readings |
| 6 | Build and tests work from the terminal | CMake is the source of truth; no IDE is required |

Invariant 5 is the easiest to lose sight of because it spans both storage and composition:
without `S` watermarks and `restore_sequences`, a process restarted on a drained queue
would emit sequence 1 again and the consumer would drop fresh data as duplicates -- data
loss caused by the very mechanism built to prevent it.

---

## 12. What Was Exercised in This Version

Record of what V1.0 actually verified, and by what means -- separating "proven working"
from "compiles and has a unit test".

| Area | How It Was Verified |
|---|---|
| gcc debug, clang debug, sanitizers, release | all four workflows, 7/7 test suites passing in each |
| static gates | `check-format`, `tidy`, `cppcheck`, layer rules, architecture graph, `shellcheck`, `actionlint` |
| uplink against real broker | `scripts/mqtt-e2e-check.sh` against Mosquitto 2, topic and payload verified |
| full SocketCAN path | `scripts/vcan-demo.sh run` on `vcan0`, real J1939 frames -> broker |
| resilience to broker outage | `scripts/vcan-demo.sh offline`: 20 records persisted on disk, drained in order |
| sequence continuity across restart | process restarted on existing journal (both pending and drained) continues numbering |
| durability under `SIGKILL` | `crash_safety_tests`, four kill points, including under sanitizers |
| MQTT keep-alive | idle connection past 1.5x interval stays alive and subsequent publish confirms |
| systemd unit | verified with `systemd-analyze verify`; tested under declared sandboxing with `<N>` prefixes filtering via `journalctl -p` |
| CLI error paths | unknown flag, missing value, out-of-range port, invalid identity, missing CAN interface, inaccessible journal |
| reproducible CD packaging | `ci/jobs/package.sh` (`.deb`, `.tar.gz`, `SHA256SUMS`, smoke test, atomic `packaging/install.sh`) on `amd64` and `arm64` |

### Known Limitation

The queue is **unbounded**: compaction removes `ack` markers, not pending readings, and
nothing caps size, age, or depth. An unreachable broker for long enough fills the disk,
`push` fails, and the collector exits -- during the exact prolonged outage it exists to
survive. This is not an oversight: any bound requires deciding what to discard, which
conflicts with Invariant 1 and must be designed explicitly. The full rationale and options
are in [ARCHITECTURE.md](ARCHITECTURE.md#known-limitation-the-queue-is-unbounded).

### Out of V1.0 Scope

Recorded so they are not mistaken for missing pieces: metrics and Prometheus, dashboard,
multiple equipments per process, Go MQTT consumer, TLS on the uplink, and DauerSim as a
frame source. The recommended continuation order is at the end of
[ARCHITECTURE.md](ARCHITECTURE.md#next-direction).
