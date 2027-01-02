# ADR-0007 -- Renode for Full-System Emulation

Status: **Proposed**. Owner request on 2026-12-10; implementation contingent on the spike
below.

## Context

Today CI covers aarch64 in two ways, both at process level:

- hosted arm64 runner (`ubuntu-24.04-arm`): matching architecture, but gigabytes of RAM, fast
  disk, and a trustworthy clock;
- user-mode QEMU (`qemu-aarch64` via binfmt) on developer workstations.

Neither reproduces what the failure model ([03](../03-failure-model.md)) treats as the normal
case: 512 MB RAM, boot without a wall clock (D-08), vanishing network, saturated CAN, slow
disk. Renode emulates the entire machine (CPU, memory, peripherals, and virtual time) and is
deterministic: the same run with the same seed yields the same result, turning scenario
failures reproducible rather than "flaky."

Facts verified on 2026-12-10:

| Item | Fact |
|---|---|
| Current release | v1.17.1 (2026-11-23), with portable Linux x86_64 and arm64 packages |
| Official Docker image | `antmicro/renode`, latest versioned tag 1.16.1, amd64 only |
| Raspberry Pi Zero 2 W (BCM2710A1) | **no model** in v1.17.1 |
| Generic Cortex-A53 | `platforms/cpus/cortex-a53-gicv3*.repl`, `platforms/boards/cortex_a53_virtio.repl` |
| Linux-capable A53 boards | ZynqMP (zcu102/104/106), NXP i.MX 8M Plus |

## Decision

Renode enters as a **third verification layer** on aarch64. It replaces neither the arm64
runner nor the real Pi hardware bench:

| Layer | Catches | Does not catch |
|---|---|---|
| arm64 runner (PR) | architecture differences: alignment, unsigned `char`, byte order | constrained RAM, time, peripherals |
| Renode (nightly) | 512 MB system, no-RTC boot, deterministic virtual-time fault injection | real performance, BCM2710 drivers |
| Pi Zero 2 W bench (M2) | performance, real microSD, real Wi-Fi (RNF-10..14, RNF-90) | deterministic replay |

Intended usage:

- `cortex_a53_virtio` board with 512 MB RAM, minimal aarch64 Linux (Buildroot), and the
  collector;
- Robot Framework scenarios (`renode-test`): wrong-clock boot, broker drop and recovery, full
  disk, CAN burst;
- `renode` job runs in `nightly` only: booting emulated Linux takes minutes and does not fit
  in PR time budgets;
- Renode pinned by version and SHA-256 of the portable tarball inside a dedicated CI image.

## Rejected alternatives

| Alternative | Reason |
|---|---|
| Full-system QEMU (`qemu-system-aarch64`) | emulates the machine, but lacks deterministic virtual time and scripted peripheral fault injection |
| Real Pi bench only | non-deterministic and cannot run nightly without dedicated attached hardware |
| `antmicro/renode:1.16.1` image | behind v1.17.1 and lacks arm64 support |

## Spike (before Accepted)

1. Boot aarch64 Linux on `cortex_a53_virtio` with 512 MB inside the CI image.
2. Run the collector test suite inside the guest and measure wall-clock cycle time.
3. Verify whether Renode provides a CAN controller model connectable to a hub with a Linux
   SocketCAN driver; if not, inject CAN over `vcan` inside the guest.
4. Measure Renode's host memory footprint: it enters the RAM budget of `ci/run-local.sh`.

## Consequences

- Requires a pinned, reproducible aarch64 kernel + rootfs pipeline (Buildroot): that is the
  main cost, so the job lands in M2 alongside the hardware bench.
- Declared difference: the emulated SoC is not the BCM2710. Everything SoC-specific (Wi-Fi,
  SD controller, GPIO) continues to be verified on the real bench.
