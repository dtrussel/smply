# Roadmap

This file says where smply stands, where its open work is tracked, and which
questions are undecided. The work itself is in
[GitHub Issues](https://github.com/dtrussel/smply/issues)
([ADR-0028](decisions/ADR-0028-github-issues-as-the-tracker.md)). This file is
**not** a history either: the commit that closes an issue says what changed
([ADR-0018](decisions/ADR-0018-maintenance-process.md)).

The library was built in numbered development phases. The last commit that
still has their outcome write-ups and the session log is `97f1647`. Read them with
`git show 97f1647:docs/roadmap.md` and `git show 97f1647:docs/handoff.md`. ADR
bodies still cite those phase IDs. The last roadmap that was itself the backlog
is `git show 11101ed:docs/roadmap.md`.

## Current state

The library is feature-complete for what it exists to do:
* SMP framing, reassembly and request correlation;
* the OS and image management groups;
* the statistics and settings management groups (groups 2 and 3), traced to
  Zephyr's source and run against the BL54L15 bench;
* MCUboot image handling;
* the upload state machine and `FirmwareUpdater`;
* a reference WinRT BLE adapter and a Windows DFU tool;
* serial console framing, and a reference serial port adapter with an example;
* several images of one device in one update, including images the device
  commits itself after the client images are confirmed, and a reader for
  nRF Connect SDK's multi-image package (ADR-0021, ADR-0022);
* updates that follow the device's MCUboot mode (ADR-0025): the mode read
  through OS command 8, a refusal before anything is sent for an update the
  mode cannot carry out or a downgrade the device would refuse, and direct-XIP
  devices updated from one file, one build per slot, or a direct-XIP package.

Its released version is 0.3.0. The Windows side has updated real devices from
two hardware benches, a NUCLEO-WB55RG and a BL54L15 DVK (nRF54L15, nRF Connect
SDK), including from a fresh clone consumed out of tree. The reference serial
port adapter (`transports/serial_port/`) has updated the stub device over a
pseudo-terminal in CI and the BL54L15 over its console UART. The multi-image
update and the MCUboot-mode handling have not met a device that exercises them:
they run against the simulator and the stub device only.

## Open work

* **In progress:** [the assigned issues](https://github.com/dtrussel/smply/issues?q=is%3Aissue+is%3Aopen+assignee%3A*).
* **Ready to pick up:** [`ready-for-agent`](https://github.com/dtrussel/smply/issues?q=is%3Aissue+is%3Aopen+label%3Aready-for-agent),
  or [`ready-for-human`](https://github.com/dtrussel/smply/issues?q=is%3Aissue+is%3Aopen+label%3Aready-for-human)
  for work that needs the hardware bench, an account or a person's judgement.
* **To be evaluated:** [`needs-triage`](https://github.com/dtrussel/smply/issues?q=is%3Aissue+is%3Aopen+label%3Aneeds-triage).
* **Parked:** [`deferred`](https://github.com/dtrussel/smply/issues?q=is%3Aissue+is%3Aopen+label%3Adeferred).
  Each body says **When** the item becomes worth doing.

What each label means is in
[`agents/triage-labels.md`](agents/triage-labels.md).

**The road to 1.0 is a proposal.** Declaring 1.0 is a decision, not a side-effect
(ADR-0016). Issues [#30](https://github.com/dtrussel/smply/issues/30) to
[#36](https://github.com/dtrussel/smply/issues/36) are what a whole-project review
on 2026-12-12 proposed would earn it. Accepting them means writing an ADR of 1.0
criteria; nothing is decided until then.

## Open questions

Resolving a question means an ADR or a documentation change, not a code
comment. An open one links the issue that carries its discussion. The IDs are
stable, because code and documents cite them, and `check_docs.py` R2 checks
that every cited ID is defined here.

| ID | Question | Status and notes |
| -- | -------- | ---------------- |
| O1 | Which licence for smply itself? | **Resolved: Apache-2.0**, with `LICENSE`, `NOTICE` and an SPDX identifier in every source file. |
| O2 | Should smply probe SMP v2 and fall back to v1? | **Resolved: no.** v1 stays the default and v2 is an explicit opt-in (`SmpClientConfig::smp_version`). Resolved from hardware; see ADR-0010's status note. |
| O3 | Raise `max_in_flight` above 1 using `buf_count`? | **Open** ([#37](https://github.com/dtrussel/smply/issues/37)). The peer reports `buf_count` 4 beside `buf_size` 2475 (protocol-notes §8), so server buffering is not what limits smply to one request. The open question is whether the throughput gain is worth giving up the retransmission reasoning of ADR-0010. Answering it needs a new ADR, because pipelining changes ADR-0010's premise about which offset is authoritative and ADR-0006's about non-interleaved fragments. It also needs a `ServerSimulator` that models `buf_count`. |
| O4 | Is `MemoryImageSource` enough, or does the library want a `FileImageSource`? | **Resolved: `MemoryImageSource` only.** A file-backed source is a dozen lines in the application. The examples share one in `support/dfu_app/`. |
| O5 | Multi-image (image ≥ 1) in `UpdatePlan`: exercise it, or document it as untested? | **Resolved: exercised, and extended** ([ADR-0021](decisions/ADR-0021-multi-image-update.md)). Every decision is scoped to one image, and every confirm names its image by hash. Several images of one device go in one update with one reset, each committed by smply (`Client`) or by the device (`Device`, per the contract in `multi-image.md`). `support/dfu_package/` reads nRF Connect SDK's multi-image package. Covered by `ServerSimulator`'s N image pairs and device-committed mode, the stub device, and the examples' package ctests. Not yet run against a multi-image device. |
| O6 | Expose a `std::error_code` interop layer? | **Open** ([#38](https://github.com/dtrussel/smply/issues/38)). Only if a consumer asks. |
| O7 | Does a device reset drop a serial link, and what should `FirmwareUpdater` assume? | **Open for USB CDC only** ([#39](https://github.com/dtrussel/smply/issues/39)). ADR-0020's answer needs no core change. A USB CDC port that vanishes is reported by the adapter as `on_disconnected`, so `AwaitingDisconnect` ends at once. A hardware UART that stays open reports nothing, so the updater moves on when `UpdatePlan::disconnect_grace` expires; a serial application sets that to a few seconds. On `ReconnectRequired` the application reopens by path in both cases, and a stable path such as `/dev/serial/by-id/…` covers a port that returns renamed. `examples/serial_dfu/`'s two ctests show both shapes against a pty stub, the renamed CDC case included. **Measured for a UART that stays open** (BL54L15 bench, 2026-10-05): over the J-Link VCOM, four `serial-update` runs saw the reset as `grace`, reopened by path and completed with no SMP timeout, and the boot output was discarded as console noise. **Assumed, not measured:** that a real CDC port reports the hang-up at all, and how long it is gone. The nRF54L15 has no USB; closing this needs one `serial-update` run against a device on a USB CDC port. |
