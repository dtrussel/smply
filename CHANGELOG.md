<!-- SPDX-License-Identifier: Apache-2.0 -->

# Changelog

All notable changes to smply are recorded here, in the format of
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

smply follows [Semantic Versioning](https://semver.org/). **The stable surface
is `include/smply/` plus the installed transport headers**; everything under
`support/`, `tests/`, `examples/` and `transports/winrt_ble/` is outside it and
may change in any release. While the version is `0.x`, a minor bump may break
even the stable surface — that is what `0.x` means.
[ADR-0016](docs/decisions/ADR-0016-installed-package-and-versioning.md) is the
full policy.

This file starts at `0.1.0`. The development history before that release is in
git; commit `97f1647` is the last to carry the per-phase record in
`docs/roadmap.md` and `docs/handoff.md`.

## [Unreleased]

### Added

* **`smply::run`, a new installed target** with `smply::UpdateRun`, which
  drives one update to its end through three hooks (open a link, approve the
  image, observe events), and the `ReconnectPolicy` and `DispatcherWait` it
  uses, in `smply/run/` (ADR-0027). They were `smply::dfu_app` support code;
  an out-of-tree application can now link them with `find_package(smply)`.

* **`ImageManagement::resumable(handle)`**: whether a dropped link suspended
  the upload, so that `resume()` continues it. It is already true inside the
  completion callback that reports the drop.
* **`Error::os_error()`**, the operating system's own error behind a
  transport failure, as a `std::error_code`, and `with_os_error()` to attach it
  (ADR-0026, amending ADR-0002). The serial port adapter attaches `errno` or
  `GetLastError()`, and the WinRT adapter the `HRESULT` of every
  `hresult_error` it catches, in the new `smply::transport::hresult_category()`.
  `to_string(const Error&)` renders it. It is a diagnostic: `operator==`
  ignores it, as it ignores `where()`, and the core never sets it.

### Changed

* **Breaking: one pump.** `SmpClient::poll(now)` now drives the timers of every
  `FirmwareUpdater` built over that client, and `SmpClient::next_deadline()`
  includes their deadlines. `FirmwareUpdater::poll()` and
  `FirmwareUpdater::next_deadline()` are removed (ADR-0027, amending ADR-0003).
  Delete the `updater.poll(now)` call and wait on `client.next_deadline()`
  alone; the order and the time every timer sees are unchanged. A debug build
  asserts in `~SmpClient` that no updater outlives its client, which the
  documentation already required.
* **Breaking: `UpdateRun`, `ReconnectPolicy` and `DispatcherWait` moved** from
  `smply::dfu_app` (`support/dfu_app/`) to `smply` (`smply/run/`, target
  `smply::run`). **`ReconnectSettings{}` now means "do not reconnect"**: the
  installed type carries no defaults, because they were one bench's
  measurements (ADR-0027). The old values, 500 ms doubling to 8 s with six
  attempts, are `dfu_app::bench_reconnect_settings()`, which the examples use.
* **An image source that fails with `Disconnected` now fails the update.**
  `FirmwareUpdater` used to read any `Disconnected` upload failure as a
  dropped link and ask for a reconnect, whose resume `ImageManagement` then
  refused with `InvalidState`. It now asks `ImageManagement::resumable()`, and
  only an upload the device link suspended is resumed. The update fails with
  the source's own error, and `ReconnectRequired` is not sent.
* **`dfu_app::UpdateRun` starts the update itself**, in `run(source, plan)` or
  `run(targets, plan)`; `run()` with no arguments carries on one a stop or a
  timeout left running. `event_handler()` is gone, so no caller can start the
  update with another handler and leave the run deaf, and a refused start is
  `RunEnd::Refused`. A `confirm()` or `resume_after_reconnect()` the updater
  refuses now cancels the update and ends the run as `ErrorCode::Internal`;
  it used to be ignored, leaving the update waiting for ever. It was support
  code then; it is now `smply::UpdateRun`, installed (see above).
* **The examples' stub device runs the MCUboot mode it reports.** It used to
  report `--stub-mode` and swap with revert whatever it claimed. Its boot
  rules now come from the boot model `ServerSimulator` decides with
  (`support/boot_model/`): a direct-XIP stub runs from either slot and takes
  the upload into the one not running, plain direct-XIP answers set-state
  `ENOTSUP`, and an upgrade-only stub overwrites. A stub with two images
  refuses a client confirm of image 1 (`IMAGE_CONFIRMATION_DENIED`, a flat
  `rc=1` to the examples' SMP v1), as a default Zephyr build does
  (protocol-notes A27), so `cli_dfu --demo-package --commit 1=client` now
  fails. The simulator stays the reference for the
  wire.

### Fixed

* **The example tools print every error escaped.** A device's `rsn` reached
  the terminal raw in `cli_dfu`, `serial_dfu` and `winrt_ble_dfu` (security.md
  T12). The three now share one update command,
  `support/dfu_app/update_command.hpp`: the shared flags, one set of rules for
  them, the event lines, and the report, each error through `printable()`. The
  rules are the strictest the tools had, so `winrt_ble_dfu --mode
  confirm-only` now refuses an `--image` it would not have read.
* **The weekly OSV scan checked nothing.** OSV-Scanner counted the SBOM's two
  `pkg:github` packages and then dropped both as unscannable, and the job
  reported success. `osv.yml` now runs `tools/osv_query.py`, which asks OSV
  about each dependency by its pinned commit and fails when it establishes
  nothing, including when a canary commit OSV is known to flag comes back
  clean. Findings stay advisory.
* **`serial_dfu` and `winrt_ble_dfu` said too little when an update failed.**
  They printed the error and the bootloader mode and stopped, so a failure
  that left a swap scheduled read as if nothing had changed. They now print
  what `cli_dfu` always did: each image's line and the warning that the next
  reset reverts the unconfirmed swap. The lines are shared, in
  `support/dfu_app/console_report.hpp`.

## [0.3.0] - 2026-10-09

A feature release. **smply now asks the device which MCUboot mode it runs**
and never sends a command the mode cannot carry out, or promises a revert
the mode does not have (ADR-0025). That makes direct-XIP devices updatable,
from one file, one build per slot, or an nRF Connect SDK direct-XIP package.
It also adds the statistics and settings groups, a reference serial port
adapter and its example, and several images of one device in one update with
a reader for nRF Connect SDK's multi-image package. **It breaks the API and
changes behaviour in the places listed under "Changed"**, which is what `0.x`
allows (ADR-0016): above all, an upgrade-only device is now refused unless the
plan sets `allow_no_revert`.

### Added

- **The MCUboot mode, read from the device** (ADR-0025). `OsManagement`
  reads bootloader information, OS command 8: `bootloader_name()` and
  `bootloader_mode()`, which returns `BootloaderMode` (`McubootMode`, the raw
  number, and `no_downgrade`). `FirmwareUpdater` asks for it in a new
  `QueryingBootloader` state. `UpdateReport` records the mode in
  `bootloader_mode` and where it came from in `mode_source`; the plan's
  `fallback_mode` is used when the device reports none. A device without the
  command updates exactly as before. A timeout or a lost link during the query
  fails the update before anything is sent. New bound in `smply/limits.hpp`:
  `kMaxBootloaderNameLength`. The example tools take `--fallback-mode` and
  print the mode.
- **Updates the device's mode cannot carry out are refused before anything is
  sent** (ADR-0025): the new `ErrorCode::UpdateRefused`, with the reason in
  `UpdateReport::refusal` (`Refusal`). Single slot, the firmware loader, RAM
  load and single-slot RAM load are refused (`UnsupportedMode`).
- **Direct-XIP devices can be updated** (ADR-0025). With revert, the update
  is the ordinary test, reset and confirm, in whichever slot is not running.
  Without revert, set-state does not exist, so the update is refused unless
  the plan sets `allow_no_revert`; then it uploads, resets, and succeeds when
  the device runs the new image, with no set-state sent and no confirm asked
  for. Several images on a direct-XIP device are refused
  (`Refusal::MultiImageUnsupported`). `ImageReport::upload_slot` and
  `UpdateReport::upload_slot` record the slot the image went to, and
  `rolled_back` now also covers a direct-XIP device that kept its old slot.
  An image can be given as one build per slot
  (`ImageTarget::secondary_source`, `--image-secondary` in the example tools),
  and the build for the free slot is the one sent. `support/dfu_package` reads
  an nRF Connect SDK direct-XIP package as one image with both builds
  (`PackageImage::secondary`, `PackageImage::slot`), and `PackageUpdate` passes
  both on. A QSPI split-image direct-XIP package is refused by name.
- **An older image is refused before it is sent** when the device reports
  downgrade prevention (ADR-0025, `Refusal::Downgrade`), with MCUboot's own
  comparison: major, minor and revision, never the build number.
  `UpdatePlan::check_downgrade = false` (`--no-downgrade-check` in the
  example tools) turns it off; the device still refuses at boot.
- **The statistics and settings management groups** (MCUmgr groups 2 and 3).
  `StatisticsManagement` lists statistics groups and reads one group's
  counters; `SettingsManagement` reads, writes and erases a setting and asks
  the device to commit, load or save; `SaveOptions::timeout` gives a save its
  own deadline. Setting values are bytes, returned and sent exactly. `statistics_error()` and `settings_error()` read each group's
  own codes, like `image_error()`. New bounds in `smply/limits.hpp`:
  `kMaxStatisticsNameLength`, `kMaxStatisticsGroups`, `kMaxStatisticsFields`,
  `kMaxSettingNameLength` and `kMaxSettingValueLength`. Traced to Zephyr's
  source (`docs/protocol-notes.md` §10, §11) and run against the BL54L15 bench
  under SMP v1 and v2. A new fuzz target, `fuzz_cbor_statistics`, covers the
  statistics decoders.
- **`Transport::message_overhead()`**
  ([ADR-0024](docs/decisions/ADR-0024-transport-message-overhead.md)): the
  bytes a device's receive buffer spends per message beyond the SMP message.
  The core takes it off the device's `buf_size` when it sizes an upload. It is
  defaulted to 0, so an existing adapter compiles and behaves as before;
  `SmpClient::transport_message_overhead()` forwards it.
  `transport::kSerialMessageOverhead` (4) is the serial framing's value.
- **A reference serial port adapter**, `smply::serial_port`
  (`transports/serial_port/`). It is a `Transport` over a UART, a USB CDC ACM
  port or any tty, carrying MCUmgr's console framing. It has POSIX (`termios`)
  and Win32 (overlapped I/O) implementations behind one header, and one I/O
  thread of its own that marshals through the application's `Dispatcher`.
  `counters()` surfaces what the link discarded, including
  `LineSplitter::dropped_lines()`. It is **not installed**: a reference adapter
  like `winrt_ble`, outside the stable surface
  ([ADR-0020](docs/decisions/ADR-0020-serial-port-reference-adapter.md)).
  Tested over a pseudo-terminal in CI. The Win32 half is compiled by CI and
  has run whole updates against the BL54L15 bench over a J-Link VCOM.
- **`examples/serial_dfu/`**: the DFU loop over a serial port. With `--port`
  it drives a device. Without it, and on POSIX only, it runs a whole update,
  reset included, against the stub device behind a pseudo-terminal, as two
  ctests covering a UART that stays open and a USB port that vanishes and
  returns renamed (roadmap O7). `--max-message` raises the adapter's cap, and
  a third ctest uses it to make the device's buffer the binding limit.
- Serial HIL cases for the bench's console UART.
- **A second hardware bench**, a BL54L15 DVK (nRF54L15, nRF Connect SDK), as
  `--profile bl54l15` of every bench script (`tests/hil/README.md`).
- **Several images of one device in one update**
  ([ADR-0021](docs/decisions/ADR-0021-multi-image-update.md),
  [`docs/multi-image.md`](docs/multi-image.md)).
  `FirmwareUpdater::start(std::span<const ImageTarget>, plan, callback)`
  stages every image, resets once, and confirms only after every image the
  device commits itself runs on trial. The device commits those images when
  smply confirms image 0, and smply waits to see it, so `Completed` means the
  whole set is committed
  ([ADR-0022](docs/decisions/ADR-0022-device-images-commit-after-client.md)).
  New types: `ImageTarget`, `CommitBy` (`Client` or `Device`) and
  `ImageReport`, whose `applied` and `committed` say how far each image got.
  `UpdateReport::images` reports each image. `UpdatePlan::apply_timeout` and
  `apply_poll_interval` bound each of the two waits, in the new states
  `UpdateState::AwaitingDeviceApply` and `AwaitingDeviceCommit`. A read that
  finds the link gone during either wait asks the application to reconnect
  and carries on, since the link may run through the MCU being updated; a
  read that times out is retried. The device contract for a device-committed
  image is `docs/multi-image.md`. Tested against the simulator and the stub;
  nothing multi-image has run on hardware.
- **`smply::dfu_package`** (`support/dfu_package/`, not installed): reads the
  multi-image `dfu_application.zip` nRF Connect SDK's sysbuild writes, stored
  zips only, and checks the manifest against the images' own headers. It
  reports each image's MCUboot dependency TLVs, and refuses a package whose
  images depend on a newer version of another image it carries, compared as
  a default MCUboot compares them. Hand-written, bounded, and fuzzed
  (`fuzz_dfu_package`). `smply::dfu_app::PackageUpdate` turns a package
  file into `start()`'s image list.
- `--package`, `--demo-package`, `--commit` and `--apply-fails` in `cli_dfu`
  and `serial_dfu`, and three ctests that run a two-image package end to end.

### Changed

- **An upgrade-only (overwrite) device is refused by default** (ADR-0025,
  `Refusal::RevertUnavailable`). `TestThenConfirm` promises a trial boot the
  device can revert, and an overwrite device has none: the image is copied
  into place for good at the reset. Before, smply ran the update and reported
  it as an ordinary test-then-confirm. **To keep the old behaviour**, set
  `UpdatePlan::allow_no_revert`, or pass `--allow-no-revert` to the example
  tools; `UploadOnly` is never refused for this. The device must report its
  mode for this to apply, or the plan must supply it as `fallback_mode`.
- **Over serial, upload messages now fit the device's buffer**
  ([ADR-0024](docs/decisions/ADR-0024-transport-message-overhead.md),
  protocol-notes A25). A Zephyr device's netbuf also holds the serial length
  prefix and CRC, so it accepts `buf_size − 4`; the serial adapter reports
  that overhead and the core subtracts it. Before, a device whose `buf_size`
  was at or below the adapter's cap could be sent a message it silently
  dropped. Over BLE nothing changes.
- **A lost link or answer around the confirm no longer fails the update**
  ([ADR-0023](docs/decisions/ADR-0023-lost-link-around-the-confirm.md)). In
  `Confirming` and `VerifyingConfirmed` a dropped link asks for a reconnect
  (`ReconnectRequired`), and a lost answer is read again once. The device is
  then re-inspected: a confirmed image completes, or goes on to wait for the
  device's commit. One still on trial is confirmed again, without asking the
  application twice. Before, both failed the update and reported a revert
  that might not come. Applies to single-image updates too.
- **`UpdateState` gains `AwaitingDeviceApply` and `AwaitingDeviceCommit`.**
  An exhaustive `switch` over it no longer compiles until it handles the new
  values. `0.x` allows this
  (ADR-0016).
- **Every confirm names its image by hash.** A hashless confirm reaches only
  the device's running image, so image ≥ 1 could never have been confirmed.
  For image 0 the hash names the same slot, so single-image behaviour is
  unchanged (protocol-notes §6).
- **Every update decision is scoped to the image being updated.** Before, a
  pending swap of another image could turn a revert into "did not boot", and
  a copy of the target in another image's slot could skip an upload (roadmap
  O5, now resolved).
- `UpdateReport`'s summary fields now cover every image of the update. The
  bytes are summed, `upload_skipped` means every image was skipped, and
  `rolled_back` means any image was. For a single-image update they are
  exactly what they were.
- The examples' stub device can hold a second image it commits itself.
- The examples' stub device moved to `examples/stub_device/` and talks to a
  `DeviceLink`, so `cli_dfu` and `serial_dfu` share it. `cli_dfu` behaves as
  before.

### Documented

- `docs/multi-image.md` describes the device contract in general terms: a
  *coordinator* MCU in front of one or more *targets*, each a `Device` image,
  reached over whatever link the coordinator drives. The STM32H5 with a
  BL54L10 Bluetooth module that motivated it is kept as a worked example.
  Two targets behind one coordinator are now tested.
- Bench findings, in protocol-notes §9: an unknown statistics group is filed
  under group 63 by NCS v3.3.0's Zephyr (A35), and BLE upload time depends on
  which connection-interval update lands last (A36).

## [0.2.0] - 2026-09-25

A quality release. A structured review, from the architecture down to the
tests and CI, found and fixed what had drifted: a header cycle, internals in
the public namespace, an update event whose fields depended on its kind, docs
that no longer described the code, and CI gates that could pass without having
checked anything. It adds the coroutine and future adapters `architecture.md`
had long promised, and the serial console framing. **It breaks the API in the
places listed under "Changed"**, which is what `0.x` allows (ADR-0016).

### Added

- **`smply::asyncutil`: coroutines and futures over the callbacks**
  ([ADR-0019](docs/decisions/ADR-0019-async-adapters.md)). This is a
  header-only, installed target that the core does not link.
  - `smply/async/task.hpp`: `async::await_result<T>()` makes any `Callback<T>`
    operation awaitable, and `async::Task<T>` is a minimal eager coroutine type,
    so a sequence of commands reads as straight-line code on the pump thread.
  - `smply/async/future.hpp`: `async::post_for_future<T>()` starts an
    operation on the pump thread through a `Dispatcher` and returns a
    `std::future` for a caller on another thread.
  - `architecture.md` had promised this target, under this name, for a long
    time. It now exists.
- **MCUmgr's serial (console) framing, in `transports/serial/`.** A device with
  no radio now has a protocol implementation waiting for a port:
  `SerialFramer` turns one SMP message into console frames, `LineSplitter`
  turns arbitrary reads into lines and `SerialDeframer` turns lines back into
  whole SMP packets, CRC-verified. Header-only and portable; it ships under the
  existing `smply::transport_common`, spelled
  `#include "serial/serial_framing.hpp"` in this tree and out of an install
  prefix alike. **Not a transport** — opening the port, the reader thread and
  its `smply::Dispatcher` remain the application's, and nothing here has put a
  byte on a wire. [ADR-0017](docs/decisions/ADR-0017-serial-framing-placement.md)
  and [`design.md`](docs/design.md) §12.
- An eighth libFuzzer target, `fuzz_serial_deframe`, over the decoder — the
  first over a transport, and the first whose input is expected to be mostly
  noise.
- **The installed package gained `smply::transport_common`** — the portable BLE
  framing, link state, send-admission queue and SMP UUIDs. A third-party
  transport adapter can now be written against the package alone; before this
  it had to vendor or re-derive the fragmentation arithmetic and the
  send-admission queue. Installed headers keep their in-tree spelling
  (`#include "common/ble_framing.hpp"`) from
  `<prefix>/include/smply/transports`.
- `SECURITY.md`, this changelog, and an SPDX 2.3 SBOM generator
  (`tools/sbom.py`), generated from the same pins the build uses and published
  as a CI artefact.
- An advisory weekly **OSV-Scanner** workflow over the pinned dependency set,
  which §9 had also promised. It fails if the scan could not run, which is a
  different thing from finding nothing; its scheduled firing is unproven.
- `tests/consumption/` proves all three out-of-tree consumption modes —
  `find_package`, `add_subdirectory` and `FetchContent` — against one shared
  smoke program. Only `find_package` was covered before.

### Fixed

- **The firmware updater now recovers a lost mark-for-test over SMP v1.** It
  branched on `ImageError::ImageAlreadyPending`, which a server built with
  `CONFIG_MCUMGR_SMP_SUPPORT_ORIGINAL_PROTOCOL` translates away for a v1
  client — so a shipped recovery path could not fire at all on the commonest
  configuration, including the bench peer's
  ([`protocol-notes.md`](docs/protocol-notes.md) §9, A16 and A24). It now also
  accepts a group-less `SmpError::BadState`, which is what that translation
  produces for `NoFreeSlot`, `CurrentVersionIsNewer` and `ImageAlreadyPending`
  alike; all three want the same re-read-and-replan, and the existing one-shot
  budget still bounds it. Deliberately *not* extended to `SmpError::Unknown`,
  the same table's catch-all for eighteen codes including every flash failure.
  No public signature changed.
- The package no longer installs `include/smply/version.hpp.in`, the
  un-configured template, beside the generated `version.hpp`.
- The installed include root follows `CMAKE_INSTALL_INCLUDEDIR` instead of a
  hard-coded `include`.

### Changed

- **Breaking: `UpdateEvent` is a `std::variant`** of `UpdateStateChanged`,
  `UploadProgress`, `DisconnectExpected`, `ReconnectRequired`,
  `ConfirmationRequired` and `UpdateFinished`, replacing a struct with a `Kind`
  enum. In the struct, most fields were meaningful for one kind only, and
  `Finished` handed out a raw pointer valid only during the callback.
  `UpdateFinished` now holds its `Result<UpdateReport>` by value, and
  `ReconnectRequired::hint` replaces `reconnect_hint`. A `std::visit` over the
  event fails to compile when a kind is not handled. `smply::overloaded`
  combines lambdas into one visitor, and both examples show the idiom.
- **The upload's values move to `smply/groups/image_upload.hpp`**:
  `UploadOptions`, `UploadProgress`, `UploadResult`, `UploadHandle`, and a new
  `ProgressCallback` alias for the progress callback `upload()` takes.
  `groups/image.hpp` includes the new header, so no source changes.
- **`ImageManagement::resume()` returns an `UploadHandle`**, like `upload()`:
  the same handle when the upload resumes, and an invalid one when it is
  refused. Its callback is documented as what it always was, the callback for
  the resumed attempt, firing exactly once. The old comment said the callback
  given to `upload()` "fires again", which it never did.
- **Breaking: `UpdatePlan::image` is removed.** The plan carried the image
  number twice, in `UpdatePlan::image` and in `UpdatePlan::upload.image`, and
  the updater silently overwrote the second with the first. `upload.image` is
  now the one image number for the whole update: the image transferred,
  inspected after the reboot, marked and confirmed. Set `plan.upload.image`
  where you set `plan.image`.
- **`ImageHash` and `ImageVersion` are declared in `smply/mcuboot_image.hpp`**,
  no longer in `smply/groups/image.hpp`. The two headers depended on each other:
  the image group computes the upload `sha` with `sha256()`, and the MCUboot
  header used the image group's value types. The include now runs one way only,
  image group to image file. `groups/image.hpp` includes `mcuboot_image.hpp`, so
  code that includes the group header sees both types unchanged. **Breaking**
  only for code that reached the image group through `mcuboot_image.hpp`: it
  must now include `smply/groups/image.hpp` itself.
- **`protocol-notes.md` §8's UART subsection is rewritten from the server's own
  code** rather than from the transport specification, correcting two things
  that would each have produced a client no device accepts: "124" is a count of
  base64 *characters* and the payload figure is **93 bytes**, and the CRC
  covers the SMP packet but **not** the two-byte length prefix that precedes it
  in the encoded body. It also records the constraint that decides any
  frame-splitting scheme — every frame carries whole base64 quartets except the
  last — which was written down nowhere.
- `tools/coverage.sh` measures `transports/serial/` as well as
  `transports/common/`. A filter is a list of directories, so a new one is
  invisible until it is added.
- `tools/lint.sh` names the project's include roots to clang-tidy explicitly.
  The fuzz targets are absent from the compile database the `gates` job builds
  (`SMPLY_BUILD_FUZZERS` is on only in the fuzz preset), so clang-tidy had been
  *inferring* their command from a neighbouring directory — which happened to
  work until a fuzz target included a transport header.
- **The process is simpler**
  ([ADR-0018](docs/decisions/ADR-0018-maintenance-process.md)). The roadmap
  is a backlog, not a phase record, and there is no session log; the
  reasoning behind a change is in its commit message. `CONTRIBUTING.md`, a
  pull-request template and Dependabot (GitHub Actions only) are new.
- **CI no longer passes quietly when a tool is missing.** Under `CI=true`,
  `tools/lint.sh` fails without cppcheck and `tools/verify_gates.sh` fails on
  any skipped case. The coverage job uploads a real report (`coverage.xml`,
  `coverage-html/`); before this, the upload matched nothing. The nightly fuzz
  soak runs all eight targets, and the smoke job fails if one is left out.
- **Build presets:** `core-without-winrt` is removed; it configured exactly what
  `windows-msvc` does, and `windows-msvc` now sets `SMPLY_BUILD_WINRT=OFF`
  explicitly. The flag-leak check moved from `tests/consumer/` to
  `tests/interface_flags/`.
- `.github/workflows/hil.yml` no longer carries a nightly `schedule:`. No
  self-hosted runner is registered, so it was queueing a 90-minute timeout
  every night against nothing. `workflow_dispatch` remains, and the file
  documents how to commission a runner and restore the schedule.

## [0.1.0]

The portable library, complete, installable, and run against a device.

### Added

- **SMP protocol core** — the 8-byte header codec, streaming message
  reassembly within hard bounds, and a bounded non-allocating CBOR façade over
  QCBOR that never lets a device-supplied size reach an allocation.
- **`SmpClient`** — sequence allocation, request correlation on the full
  `(seq, group, command, op)` tuple, deadlines, cancellation, disconnect and
  transport rebinding. Callbacks are always deferred, never delivered inside
  the call that started the operation.
- **Management groups** — OS (reset, MCUmgr parameters, echo) and the whole of
  image (state read and write, erase, slot info, and upload).
- **MCUboot image handling** — header parsing, SHA-256 over a file, and the
  `IMAGE_TLV_SHA` trailer scan, kept distinct from the upload `sha` because
  conflating the two hashes is the classic client bug.
- **`FirmwareUpdater`** — the end-to-end update including the reset, the
  reconnect, the trial boot and confirmation.
- **`smply::util`** (`Dispatcher`), the thread-marshalling helper an adapter
  needs, shipped as a separate target that the core never links.
- **`smply::transport_common`**, the portable BLE helpers, and
  **`smply::winrt_ble`**, the reference Windows C++/WinRT BLE adapter.
- **Examples** — `cli_dfu`, which performs a whole update against a stub device
  on another thread and runs in CI, and `winrt_ble_dfu`, which does it over a
  real radio.
- **Install/export** with `find_package(smply)` support.
- Seven libFuzzer targets, enforced coverage thresholds, and a 16-job CI gate.

### Verified on hardware

Updates in both directions against a NUCLEO-WB55RG running Zephyr's `smp_svr`,
confirmed over a UART path the client does not touch, plus a cross-check
against a third-party client agreeing at three checkpoints including the trial
boot. Seven protocol findings came out of it, every one contradicting something
the simulated suite had accepted — among them that a real device's CBOR is
indefinite-length, and that the final upload chunk is answered only after the
device has hashed the whole image, which is why `UploadOptions` carries a
separate `final_chunk_timeout`.

[Unreleased]: https://github.com/dtrussel/smply/compare/v0.3.0...HEAD
[0.3.0]: https://github.com/dtrussel/smply/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/dtrussel/smply/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/dtrussel/smply/releases/tag/v0.1.0
