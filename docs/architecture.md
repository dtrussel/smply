# Architecture

Status: **authoritative**. Update this file in the same change that alters the
structure or behaviour it describes ([ADR-0013](decisions/ADR-0013-living-documentation.md)).

Companions: [`design.md`](design.md) (detailed mechanics),
[`protocol-notes.md`](protocol-notes.md) (wire truth), [`api.md`](api.md)
(headers), [`decisions/`](decisions/) (rationale).

---

## 1. System context

```
┌──────────────────────────────────────────────────────────────────┐
│ Windows application — examples/winrt_ble_dfu/ is a working one   │
│  • owns the thread that drives the pump, and the event loop      │
│  • owns BLE scanning, pairing, connection policy, reconnection   │
│  • owns the firmware file on disk                                │
└───────────┬─────────────────────────────────────┬────────────────┘
            │ uses                                │ uses
┌───────────▼──────────────┐        ┌─────────────▼────────────────┐
│ smply (portable core)    │◄───────┤ smply::winrt_ble             │
│ no OS / no threads / no  │Transport│ C++/WinRT GATT adapter       │
│ clock / no sockets       │ contract│ Windows-only, separate target│
└───────────┬──────────────┘        └─────────────┬────────────────┘
            │ SMP messages                        │ GATT
            └─────────────────► ◄─────────────────┘
                    ┌───────────────────────┐
                    │ Zephyr device         │
                    │  MCUmgr SMP server    │
                    │  MCUboot bootloader   │
                    └───────────────────────┘
```

smply is a **library**, not a service. It owns protocol state only.

## 2. Architectural goals

| # | Goal | How it is enforced |
| - | ---- | ------------------ |
| G1 | The core is genuinely platform independent | A CI job builds `smply::smply` + all unit tests on Linux/GCC, Linux/Clang and Windows/MSVC. A header-hygiene gate greps public headers for forbidden includes. |
| G2 | Every protocol **path** is testable without hardware | Sans-IO core: transport, clock and randomness are injected. `FakeTransport` + `ManualClock` reach every protocol path. **It does not reach every *defect*.** Three were invisible to the entire simulated suite and appeared only on runs against a radio: indefinite-length CBOR (A18), the whole-image hash latency on the final chunk (A19), and the send-admission race under load (A22). What this goal buys is regression coverage and fast iteration, not discovery. |
| G3 | Protocol layers are separable | SMP framing has no knowledge of groups; groups have no knowledge of DFU; nothing below `dfu/` knows what a firmware file is. |
| G4 | Hostile device input cannot hurt the host | Every length is validated against a configured bound before allocation; fuzzers run over the parser and reassembler. |
| G5 | New MCUmgr groups and transports are additive | A group is a leaf module depending only on `SmpClient` + the CBOR façade. A transport implements one interface. |
| G6 | A new contributor can continue from the repo alone | Living docs and ADRs, enforced by the documentation gate and the Definition of Done (ADR-0013, ADR-0018). Only the list of open work is outside the repository, in GitHub Issues (ADR-0028). |

Explicit non-goals: server-side SMP, MCUmgr groups other than 0 to 3,
image signing/verification, BLE connection management, an async framework.

## 3. Components and dependency direction

Dependencies point **downward only**. There are no upward or lateral
dependencies between peers, and no cycles. `tools/check_public_headers.py`
enforces this, for the public headers and for the directories under `src/`
([`quality-gates.md`](quality-gates.md) §10).

```
                     ┌───────────────────────────────┐
   application  ───► │ FirmwareUpdater      (dfu/)   │   DFU orchestration,
                     │  UpdatePlan, UpdateState      │   reset/reconnect protocol
                     └───────────────┬───────────────┘
                                     │
                ┌────────────────────┼────────────────────┐
                ▼                    ▼                    ▼
     ┌────────────────────┐ ┌─────────────────┐ ┌────────────────────┐
     │ ImageManagement    │ │ OsManagement    │ │ ImageFile          │
     │ (groups/image/)    │ │ (groups/os/)    │ │ (image/)           │
     │  + UploadSession   │ │                 │ │ MCUboot hdr + TLV, │
     └─────────┬──────────┘ └────────┬────────┘ │ SHA-256, ImageHash,│
               │                     │          │ ImageVersion       │
               │                     │          └────────────────────┘
               └──────────┬──────────┘            (core types only)
                          ▼
              ┌───────────────────────────┐
              │ SmpClient      (smp/)     │  request lifecycle: seq alloc,
              │  pending-request table    │  correlation, timeouts,
              │  MessageAssembler         │  cancellation, reassembly
              └───────────┬───────────────┘
                          │
          ┌───────────────┼─────────────────┬──────────────┐
          ▼               ▼                 ▼              ▼
   ┌────────────┐  ┌────────────┐   ┌─────────────┐ ┌────────────┐
   │ smp codec  │  │ cbor façade│   │ Transport   │ │ core types │
   │ (smp/)     │  │ (cbor/)    │   │ (interface) │ │ Result,    │
   │ Header,    │  │ Reader/    │   │             │ │ Error,     │
   │ encode/    │  │ Writer     │   │             │ │ Clock,     │
   │ decode     │  │  ▲ QCBOR   │   │             │ │ bytes      │
   └────────────┘  └────────────┘   └──────┬──────┘ └────────────┘
                                           │ implemented by
                          ┌────────────────┼────────────────┐
                          ▼                ▼                ▼
                 ┌─────────────┐   ┌──────────────┐  ┌─────────────┐
                 │ FakeTransport│  │ WinRT BLE    │  │ a serial    │
                 │ (tests)      │  │ (transports/)│  │ port; UDP   │
                 └─────────────┘   └──────────────┘  └─────────────┘
```

**Two more groups sit beside OsManagement**, left out of the drawing for the
same reason: `StatisticsManagement` (`groups/statistics/`, group 2) and
`SettingsManagement` (`groups/settings/`, group 3). Each is a leaf over
`SmpClient` and the CBOR façade, like `OsManagement`, and nothing above them
uses them: `FirmwareUpdater` needs neither.

**ImageManagement also depends on ImageFile**, an edge the drawing leaves out
to stay legible. It computes the upload `sha` with `sha256()`, and the two
values a device reports about an image, `ImageHash` and `ImageVersion`, are
MCUboot's and are declared in `smply/mcuboot_image.hpp`. The reverse never
holds: parsing a firmware file needs nothing above the core types.

The third box is half filled. The **protocol** half of a serial link ships in
`transports/serial/`, which frames and deframes MCUmgr's console encapsulation,
portably and with a test suite. The **port** half is `transports/serial_port/`,
a reference adapter that is not installed (ADR-0020). It has run over a
pseudo-terminal in CI and never against a device. UDP is not implemented.

### Responsibilities

| Component | Owns | Must not know about |
| --------- | ---- | ------------------- |
| **core types** (`include/smply/`) | `Result<T>`, `Error`, `ErrorCode`, `MgmtError`, `Group`, `Clock`, `Duration`, byte-buffer aliases, `limits` | anything protocol-specific beyond group identity |
| **smp codec** (`src/smp/codec.*`) | `Header` encode/decode, byte order, field validation | CBOR, groups, transports |
| **MessageAssembler** (`src/smp/assembler.*`) | turning an arbitrary byte stream into complete SMP messages; bounded buffering; resync | who sent the bytes |
| **cbor façade** (`src/cbor/`) | bounded encode/decode of the CBOR shapes smply uses; `MgmtError` extraction | SMP header, groups' meaning |
| **SmpClient** (`src/smp/client.*`) | sequence allocation, pending-request table, per-request deadlines, cancellation, retired-seq set, dispatch of decoded responses, transport binding | firmware, images, files |
| **OsManagement** (`src/groups/os/`) | reset, mcumgr params, echo | DFU policy |
| **StatisticsManagement** (`src/groups/statistics/`) | list statistics groups, read one group's counters | what a counter means |
| **SettingsManagement** (`src/groups/settings/`) | read, write, erase one setting; commit, load, save | a setting's type or encoding: values are bytes |
| **ImageManagement** (`src/groups/image/`) | image state get/set, upload request/response encoding, the upload state machine, erase, slot info | files on disk, reconnection |
| **ImageFile** (`src/image/`) | MCUboot header parse, TLV scan for `IMAGE_TLV_SHA256`, streaming SHA-256 of the file, chunk supply, the `ImageHash` and `ImageVersion` values | SMP, CBOR, transports, the image group |
| **FirmwareUpdater** (`src/dfu/`) | the update state machine, reset/disconnect/reconnect protocol with the application, progress reporting | GATT, WinRT, threads, sockets |
| **Transport** (interface) | delivering one whole SMP message outbound; delivering inbound bytes; reporting link errors | SMP semantics, sequence numbers |

### Public vs internal

* **Public**: everything under `include/smply/`. Stable, documented, no
  third-party type in any signature (no QCBOR, no WinRT, no Catch2).
* **Internal**: everything under `src/`. Free to change. Tests may include
  internal headers via a `smply::smply_internal` interface target that adds
  `src/` to the include path — production consumers cannot.
* **Adapters**: `transports/` and `examples/` are separate CMake targets,
  never linked into the core.
* **Namespaces follow the same line.** The public API is in `smply` (plus
  `smply::limits` for the constants). An internal type is in a namespace named
  after its component: `smply::smp` (the assembler), `smply::cbor`,
  `smply::groups` (the plumbing every management group shares, and the
  groups' response decoders),
  `smply::upload` (the upload state machine and its driver), `smply::image`
  (SHA-256 and the source reader), `smply::dfu` (the update state machine) and
  `smply::detail`. A function defined in `src/` that implements a public
  declaration stays in `smply`, like its declaration.

### Extension points

1. **New transport** — implement `Transport`; nothing else changes.
2. **New MCUmgr group** — a new leaf under `src/groups/`, depending only on
   `SmpClient` + the CBOR façade. `Group` is an open enum carrying a `uint16_t`.
3. **New DFU policy** — `UpdatePlan` is data; the state machine is driven by it.
4. **Alternate CBOR backend** — the seam is `cbor::Reader`/`Writer` itself.
   There is no separate backend file: the façade *is* the QCBOR binding
   (`src/cbor/reader.cpp`, `writer.cpp`), as section 10 records. Replacing the backend means reimplementing those two against
   another library behind the same interface.
5. **Alternate async style** — the callback core is the substrate; a
   futures/coroutine wrapper is a thin, optional header.

### Test seams

`Transport`, `Clock`, the `cbor` façade, `UploadSession` (pure function of
`(state, response) → action`), and `dfu::Machine` (the update decisions:
`apply(event)` returns a `Step` -- the next state, one effect and its
parameters -- with the working state, the report and the update's deadlines
private to it; time arrives as a value in each event,
[`design.md`](design.md) §8) are all individually substitutable and
individually testable. See [`testing.md`](testing.md).

## 4. Asynchronous model

**Sans-IO + explicit completion callbacks + an application-driven pump.**
Decision and alternatives: [ADR-0003](decisions/ADR-0003-async-model.md).

* Every operation takes a completion callback and returns a token to cancel
  it with. A single request (every group command, and `SmpClient::request()`)
  returns a `RequestHandle`. An upload, which is many requests, returns an
  `UploadHandle`. `FirmwareUpdater` runs one update at a time: `start()`
  returns `Result<void>` for arguments it rejects outright, and everything
  after that arrives through its event callback.
* The core performs no I/O and starts no threads. It writes to the transport
  when the application calls into it, and it makes progress on timeouts only
  when the application calls `SmpClient::poll(now)`.
* Time is a parameter, never a global. `Clock` is injectable; tests use
  `ManualClock`.
* Callbacks are invoked **from** `poll()` or from `on_bytes()` — i.e. always on
  the application's own pump thread, never re-entrantly from inside the call
  that started the operation.

Supported by construction: timeouts, cancellation, transport disconnection,
late responses, unexpected sequence IDs, bounded retries, and progress
reporting.

Futures and coroutines are wrappers over this model, not a second model
([ADR-0019](decisions/ADR-0019-async-adapters.md)). The header-only target
`smply::asyncutil` provides both, and the core does not link it:

* **`smply/async/task.hpp`: C++20 coroutines, on the pump thread.**
  `async::await_result<T>()` makes any `Callback<T>` operation awaitable, and
  `async::Task<T>` is a minimal coroutine type to write the sequence in. The
  coroutine resumes inside the completion callback, which is exactly where a
  callback chain would continue, so the threading rules below are unchanged.
* **`smply/async/future.hpp`: `std::future`, for another thread.**
  `async::post_for_future<T>()` starts the operation on the pump thread
  through a `Dispatcher` and returns a future. **Blocking on it from the pump
  thread deadlocks**, because only the pump thread can complete it.

## 5. Threading model

Decision: [ADR-0004](decisions/ADR-0004-threading-model.md).

* There is exactly one **client context**: the thread that calls `poll()`.
* `SmpClient`, the group clients and `FirmwareUpdater` are **not thread-safe**.
  All public calls on them, and all callbacks out of them, happen on the client
  context.
* `Transport::send()` is called on the client context.
* **`TransportListener::on_bytes()` / `on_error()` / `on_disconnected()` must
  also be invoked on the client context.** Marshalling from a driver thread
  (WinRT's thread pool, a serial reader thread) is the *adapter's*
  responsibility, because only the adapter knows its threading environment.
* smply ships `smply::Dispatcher` (a mutex + queue + wake callback) in a small
  utility target, `smply::util`, so adapters do not each reinvent the
  marshalling. **Nothing in `libsmply` links it** — the separation is a build
  rule, not a convention, so a change that made the core depend on it fails to
  build. Adapters and examples opt in. The same holds for `smply::asyncutil`
  (section 4). Because it is header-only, a build rule could not catch a core
  file including it, so `check_public_headers.py` rejects that instead. And for
  `smply::run` (ADR-0027): `UpdateRun` itself reads time only through its
  `UpdateWait` seam, but `DispatcherWait`, the real wait beside it, reads the
  steady clock and blocks on a condition variable, so the whole run is a
  separate target that `libsmply` never links.
* **One pump.** The application calls `SmpClient::poll(now)` and nothing else;
  it runs the client's own deadlines and deferred work, then ticks every
  `FirmwareUpdater` built over that client with the same `now`, in the order
  they were built. `SmpClient::next_deadline()` covers them all. The updater
  attaches to its client through an internal interface
  (`src/detail/client_participant.hpp`) that nothing public names.
* No hidden threads anywhere in the core. The one mention of a thread inside
  `libsmply` is `SMPLY_ASSERT_CLIENT_THREAD()`, which captures the constructing
  thread's id in `SmpClient` and asserts that later calls come from it. It is
  compiled out entirely when `NDEBUG` is defined, and it lives in `SmpClient`
  alone because that class is pimpl'd: the group clients are not, and a
  debug-only member in one of their public definitions would change its size
  between Debug and Release. Every group operation and every updater effect
  reaches the wire through `SmpClient`, so one guard covers all of them.

## 6. State ownership and lifetime

| State | Owner | Lifetime |
| ----- | ----- | -------- |
| reassembly buffer, pending requests, next seq, retired seqs | `SmpClient` | client |
| upload offset, session hash, chunk size, retry counters | `UploadState`, owned by `ImageManagement` (ADR-0008) | one upload; survives a disconnect so `resume()` can use it |
| DFU state, plan, target hash, progress | `FirmwareUpdater` | one update |
| firmware bytes | the **application** (`ImageSource`, e.g. a memory-mapped file) | ≥ the update |
| GATT session, MTU, device handle | the transport adapter | connection |

Rules:

* No owning raw pointers anywhere. `std::unique_ptr` for owned polymorphic
  objects, references/spans for borrowed ones.
* `SmpClient` **borrows** its `Transport` (reference/non-owning pointer);
  the application outlives it. Group clients borrow `SmpClient`;
  `FirmwareUpdater` borrows the group clients, and attaches to the client's
  poll until it is destroyed, so the client must outlive it (a debug build
  asserts that in `~SmpClient`).
* Buffers passed to `Transport::send()` and to `on_bytes()` are **valid only for
  the duration of the call**. A transport that queues must copy.
* Destroying a `SmpClient` with pending requests completes each of them with
  `ErrorCode::Cancelled` before returning — no callback fires after destruction.
  Destroying an `ImageManagement` mid-upload does the same for that upload, and
  for the same reason: there is no later `poll()` to defer the completion to.
  `ImageManagement` is consequently neither copyable nor movable, and must
  outlive any upload it started.
* All types are move-only where they own protocol state; no copying of
  in-flight state.

## 7. Error model

Decision: [ADR-0002](decisions/ADR-0002-result-and-error-type.md). Full types in
[`api.md`](api.md).

`Result<T> = expected<T, Error>` (`std::expected` when available, otherwise a
vendored minimal equivalent with the same subset API).

`Error` is a small value type: a machine-readable `ErrorCode`, an optional
`MgmtError { group, rc, group_scoped }` preserving the device's own numbers, an
optional device-supplied `rsn` string, and a static `const char*` call site for
logs. **Strings are never the machine-readable representation.**

`ErrorCode` categories: `InvalidArgument`, `InvalidState`, `MalformedMessage`,
`UnsupportedSmpVersion`, `MessageTooLarge`, `CborDecode`, `CborEncode`,
`ProtocolError` (MCUmgr `rc`/`err`), `UnexpectedResponse`, `Timeout`,
`Cancelled`, `TransportError`, `TransportBusy`, `Disconnected`,
`ImageMismatch`, `UpdateFailed`, `UpdateRefused`, `Internal`.

Propagation: transport and codec errors surface as the `Result` of the
affected request, and a link loss fails **all** pending requests with
`Disconnected`. When an update fails, `UpdateReport::cause` carries the
`Error` that ended it, unchanged. A step that failed on a timeout reports
`Timeout`, and a device refusal reports `ProtocolError` with the device's own
`MgmtError`. Three codes are the updater's own verdicts, used where nothing
below it failed:
* `ImageMismatch`: after the upload, no slot reports the file's image hash.
* `UpdateFailed`: the device did not end up running the new image confirmed.
  It reverted, booted something else, reports no active slot, or did not
  report the image as confirmed after a confirm. The upload also uses it when
  it stops making progress.
* `UpdateRefused`: the device's MCUboot mode rules the update out, and nothing
  was sent (ADR-0025). `UpdateReport::refusal` says which rule.

Errors are never silently swallowed and never converted to strings inside the
library.

## 8. Security and trust boundaries

Detail: [`security.md`](security.md).

```
  build/signing pipeline  │  smply (host)          │  MCUboot (device)
  ────────────────────────┼────────────────────────┼───────────────────────
  produces a SIGNED image │  transports bytes;     │  VERIFIES the signature
  holds the private key   │  checks integrity only │  decides bootability
                          │  (SHA-256 of the file) │  performs swap/revert
```

* **Everything received from the device is untrusted.** Lengths, offsets, array
  sizes, string sizes and CBOR nesting are all bounded before allocation.
* **BLE encryption is not a substitute for image signing.** Link security
  protects confidentiality and pairing, not image authenticity. smply never
  presents "connected over an encrypted link" as an authenticity guarantee.
* smply performs **no** cryptographic verification of the image. It computes a
  SHA-256 for the MCUmgr `sha` field (transfer integrity + resume) only.
* **smply emits no log output at all** — there is no logger in `include/` or
  `src/`, so there is no level to misconfigure and nothing to leak. Diagnostics
  reach the application as `Error` values, and the one field carrying device
  text (`reason()`) is length-capped and documented as attacker-controlled.

## 9. Configuration limits (defensive bounds)

Compile-time defaults in `include/smply/limits.hpp`. Some are overridable per
instance — the "Override" column says where; the rest are hard bounds on what
smply will accept from a device or a file.

| Constant | Default | Purpose | Override |
| -------- | ------- | ------- | -------- |
| `kMaxSmpPayload` | 8192 B | reject an oversized `length` before buffering | `SmpClientConfig` |
| `kMaxAssemblyBuffer` | 16 KiB | cap partial-message buffering | `SmpClientConfig` |
| `kMaxCborNesting` | 14 | bound decoder recursion; **must stay strictly below QCBOR's own limit of 15**, or QCBOR refuses first and the failure is not sticky | — |
| `kMaxInFlight` | 1 | bound the pending-request table | `SmpClientConfig` |
| `kMaxRetiredSeqs` | 64 | bound late-response suppression | `SmpClientConfig` |
| `kDefaultTimeout` | 5 s | per request | `SmpClientConfig`, `UploadOptions` |
| `kMaxImages` | 16 | entries in an image-state or slot-info response | — |
| `kMaxSlotsPerImage` | 8 | slots per image in slot info | — |
| `kMaxVersionStringLength` | 32 B | a device-reported version string | — |
| `kMaxImageHashLength` | 64 B | a device-reported image hash (SHA-512 case) | — |
| `kMaxReasonLength` | 128 B | a device-supplied `rsn` string | — |
| `kMaxEchoLength` | 128 B | echo, in both directions | — |
| `kMaxBootloaderNameLength` | 32 B | a device-reported bootloader name | — |
| `kMaxStatisticsNameLength` | 64 B | a statistics group or field name, both directions | — |
| `kMaxStatisticsGroups` | 128 | names in a statistics list | — |
| `kMaxStatisticsFields` | 256 | fields in one statistics group | — |
| `kMaxSettingNameLength` | 64 B | a setting name sent (`SETTINGS_MAX_NAME_LEN`) | — |
| `kMaxSettingValueLength` | 256 B | a setting value, both directions, and a read's `max_size` (`SETTINGS_MAX_VAL_LEN`) | — |
| `kMaxImageSize` | 16 MiB | sanity bound on a firmware file | — |
| `kMaxImageTlvs` | 256 | TLV entries scanned in an image trailer | — |
| `kUploadChunkMin` | 32 B | the MCUboot header must fit the first chunk (A7) | — |
| `kUploadChunkMax` | 512 B | upper bound before `buf_size` negotiation | — |
| `kDefaultSmpMessageBudget` | 256 B | assumed when the device does not report `buf_size` (A8) | `UploadOptions` |
| `kFirstChunkTimeout` | 30 s | implicit slot erase (A7) | `UploadOptions` |
| `kFinalChunkTimeout` | 30 s | whole-image hash before the last response (A19); ~25 KiB/s measured | `UploadOptions` |
| `kEraseTimeout` | 60 s | the synchronous erase command (A12) | `EraseOptions` |
| `kMaxChunkRetries` | 3 | retransmissions of one chunk | `UploadOptions` |
| `kMaxUploadRestarts` | 2 | server-requested restarts from zero | `UploadOptions` |
| `kMaxNoProgress` | 3 | consecutive responses that do not advance | `UploadOptions` |

## 10. Repository layout

Everything listed here is present today, and `check_docs.py` R5 fails on an
entry that does not exist. Keep it accurate: a layout that lists files which
were never written costs the next reader a search.

```
smply/
├── CMakeLists.txt              options SMPLY_BUILD_{TESTS,FUZZERS,WINRT,EXAMPLES,HIL},
│                               SMPLY_USE_SYSTEM_QCBOR, SMPLY_FORCE_FALLBACK_EXPECTED
├── CMakePresets.json           named configs used verbatim by CI
├── cmake/                      warnings.cmake  sanitizers.cmake  dependencies.cmake
│                               smplyConfig.cmake.in — the installed package's config
├── include/smply/              PUBLIC headers only — no third-party types
│   ├── bytes.hpp  clock.hpp  error.hpp  group.hpp  limits.hpp  result.hpp
│   ├── version.hpp.in          the template configured into <build>/generated/smply/
│   ├── detail/expected.hpp     C++20 fallback for std::expected (ADR-0002)
│   ├── transport.hpp           Transport + TransportListener; the contract is in the header
│   ├── smp_client.hpp          SmpClient, SmpClientConfig, RequestHandle, RawResponse
│   ├── smp/header.hpp          Operation, Version, Header, codec, response_to()
│   ├── groups/os.hpp           OsManagement, McumgrParameters, ResetOptions
│   ├── groups/image.hpp        ImageManagement, ImageState, ImageError,
│   │                           SetStateRequest, SlotInfo
│   ├── groups/image_upload.hpp UploadOptions, UploadProgress, UploadResult,
│   │                           UploadHandle, ProgressCallback
│   ├── groups/statistics.hpp   StatisticsManagement, StatisticsGroup, StatisticsField,
│   │                           StatisticsError
│   ├── groups/settings.hpp     SettingsManagement, SettingValue, SaveOptions,
│   │                           SettingsError
│   ├── image_source.hpp        ImageSource, MemoryImageSource
│   ├── mcuboot_image.hpp       ImageHash, ImageVersion, McubootImageInfo,
│   │                           parse_mcuboot_header, sha256, find_image_tlv_hash
│   ├── dfu/firmware_updater.hpp    FirmwareUpdater, UpdatePlan, UpdateMode,
│   │                           UpdateReport, UpdateEvent
│   ├── util/dispatcher.hpp     thread-marshalling helper for adapters (target smply::util)
│   ├── async/                  task.hpp  future.hpp — coroutine and future adapters
│   │                           (header-only target smply::asyncutil, ADR-0019)
│   └── run/                    update_run.hpp  reconnect_policy.hpp  dispatcher_wait.hpp
│                               — UpdateRun, the loop that starts an update and
│                               drives it to its end through three hooks (open a
│                               link, approve, observe) and the UpdateWait seam;
│                               ReconnectPolicy, the backoff arithmetic with no
│                               numbers; DispatcherWait, the real wait (target
│                               smply::run, ADR-0027)
├── src/
│   ├── core.cpp                system_clock, group_name, to_string
│   ├── version.cpp
│   ├── smp/                    codec.cpp  assembler.{hpp,cpp}  client.cpp
│   ├── cbor/                   cbor.hpp  reader.cpp  writer.cpp  mgmt_error.{hpp,cpp}
│   │                           — reader/writer ARE the QCBOR backend; there is no
│   │                             separate backend file
│   ├── groups/                 common.hpp — what every group shares: send(), reject(),
│   │                           the decode plumbing (namespace smply::groups)
│   ├── groups/os/              os_management.cpp
│   ├── groups/statistics/      statistics_management.cpp
│   ├── groups/settings/        settings_management.cpp
│   ├── groups/image/           image_management.cpp  decode.{hpp,cpp}  upload_session.{hpp,cpp}
│   │                           upload_driver.{hpp,cpp}
│   ├── image/                  image_source.cpp  mcuboot_header.cpp  tlv.cpp
│   │                           sha256.{hpp,cpp}  source_reader.hpp  image_values.cpp
│   ├── dfu/                    update_state_machine.*  firmware_updater.cpp
│   ├── util/                   dispatcher.cpp — built as smply::util, NOT into libsmply
│   ├── run/                    update_run.cpp  dispatcher_wait.cpp — built as smply::run,
│   │                           NOT into libsmply
│   └── detail/                 client_thread.hpp — debug-only client-context assertion;
│                               narrow.hpp — narrow_cast and checked_narrow;
│                               client_participant.hpp — how a FirmwareUpdater
│                               attaches to its client's poll (ADR-0027)
├── transports/
│   ├── common/                 ble_framing.hpp  link_state.hpp  smp_ble_uuid.hpp
│   │                           send_queue.hpp — portable, header-only
│   │                           smply::transport_common; built and tested everywhere,
│   │                           and installed as part of the package (ADR-0016)
│   ├── serial/                 crc16.hpp  base64.hpp  serial_framing.hpp —
│   │                           MCUmgr's console framing, both directions. Portable and
│   │                           header-only, shipped by the SAME target as common/
│   │                           rather than a fourth one (ADR-0017). The port —
│   │                           termios, CreateFile, a reader thread — is the
│   │                           application's and is not here
│   ├── serial_port/            smply::serial_port, the reference serial port adapter, NOT
│   │                           installed (ADR-0020): serial_port_transport.hpp — the
│   │                           Transport, with one I/O thread of its own;
│   │                           serial_port_config.hpp  serial_link.hpp — configuration,
│   │                           counters, and the byte-level halves both platforms share;
│   │                           serial_link_core.{hpp,cpp} — the transport itself on every
│   │                           platform: its State, close()'s order, delivery, counting;
│   │                           posix/ — termios and poll(); win32/ — CreateFile and
│   │                           overlapped I/O, compiled by CI, run on a port only on the
│   │                           bench. Each platform is a PlatformPort and four functions
│   └── winrt_ble/              Windows-only smply::winrt_ble, behind SMPLY_BUILD_WINRT.
│                               Compiled by CI; exercised on the bench: see its README
├── support/                    shared by the tests and the examples, part of neither
│   ├── minicbor/               a CBOR codec independent of src/cbor/, used by the
│   │                           test doubles and the stub device. smply::minicbor
│   ├── boot_model/             the boot model (testing.md §2): a device's slot table
│   │                           and what MCUboot and the image group do to it, with
│   │                           its own image reader, independent of src/image/.
│   │                           Pure; ServerSimulator and the stub device decide
│   │                           through it. smply::boot_model, not installed,
│   │                           unit-tested
│   ├── dfu_app/                what a DFU *application* needs and the library
│   │                           deliberately does not ship: FileImageSource,
│   │                           bench_reconnect.hpp (the tools' reconnect numbers
│   │                           and the bench measurements behind them),
│   │                           UpdateInputs (a file, a build
│   │                           per slot or a package file into FirmwareUpdater
│   │                           targets, a package optionally refused for another
│   │                           board), the tools' MCUboot-mode option,
│   │                           printable() (untrusted text escaped for a
│   │                           terminal), console_report.hpp (the report
│   │                           lines every tool prints, a failure's included),
│   │                           update_command.hpp (the tools' shared flags,
│   │                           the one set of rules for them, and the update's
│   │                           console: events, escaped errors, the report).
│   │                           smply::dfu_app, over smply::run, used by the
│   │                           examples, unit-tested
│   └── dfu_package/            the multi-image DFU package reader (ADR-0021): a
│                               stored-zip lister, a bounded JSON reader, the
│                               manifest cross-checks and the board check
│                               (BoardName, check_board). smply::dfu_package, not
│                               installed, unit-tested and fuzzed
├── examples/
│   ├── stub_device/            stub_device.hpp  demo_image.hpp  demo_package.hpp
│   │                           demo_image_file.hpp  device_link.hpp — the pretend
│   │                           device both portable examples drive, behind a
│   │                           DeviceLink, optionally with a second image, by default
│   │                           one it commits itself; and the demo image and two-image package it is
│   │                           given, and the temporary file the image is read from.
│   │                           Its boot rules are smply::boot_model's, in the mode it
│   │                           reports; not a wire reference
│   ├── cli_dfu/                the portable DFU example: main.cpp drives UpdateRun
│   │                           through its three hooks;
│   │                           loopback_transport.* is the link to the stub device. Runs
│   │                           in CI, --flaky-reconnect, --demo-package and --board
│   │                           included
│   ├── serial_dfu/             the same loop over smply::serial_port: main.cpp, and
│   │                           pty_stub.* — the stub device behind a pseudo-terminal, in
│   │                           a UART and a USB CDC reset shape. Runs in CI, a two-image
│   │                           package included; see README.md
│   └── winrt_ble_dfu/          the same loop over a real radio, on Windows.
│                               Compiled by CI; runs on the bench: see its README
├── tests/
│   ├── support/                fake_transport.*  manual_clock.hpp  message_builder.hpp
│   │                           image_builder.hpp  fake_image_source.hpp
│   │                           cbor_shapes.hpp  server_simulator.*
│   │                           — built as smply_test_support, shared by both suites
│   ├── unit/                   per-component
│   ├── serial_port/            test_serial_port.cpp — the serial adapter on a pseudo-terminal:
│   │                           a real tty and a real thread, so its own executable
│   ├── component/              harness.hpp  simulated_wait.hpp  test_simulator.cpp
│   │                           test_round_trip.cpp  test_firmware_update.cpp
│   │                           test_update_run.cpp  test_async.cpp
│   │                           — the real stack over FakeTransport + ServerSimulator;
│   │                           every whole update runs through UpdateRun, with
│   │                           SimulatedWait as its wait under ManualClock
│   ├── fuzz/                   libFuzzer targets + committed corpora (not in ctest)
│   ├── interface_flags/        interface_flags_check.cpp — the flag-leak gate: links
│   │                           smply::smply with -Wall only and must build clean
│   ├── consumption/            smoke.cpp plus one project per mode —
│   │                           find_package/ add_subdirectory/ fetchcontent/ —
│   │                           driven out of tree by tools/check_install.sh
│   └── hil/                    hardware interoperability, opt-in (SMPLY_BUILD_HIL, preset
│                               windows-hil): test_hil_cases.cpp over support/rig.* and
│                               support/bench.*; test_hil_mgmt.cpp — statistics and
│                               settings groups; test_hil_serial.cpp — the serial adapter
│                               on the console UART; run_hil.py supervises the case suite and
│                               crosscheck.py the third-party comparison; firmware/ is the
│                               reproducible peer per bench profile (build_peer.py and
│                               flash_baseline.py take --profile; the WB55's manifest and
│                               peer.conf; bl54l15/ with peer.conf, sysbuild.conf and a
│                               bench-only bench_module/); tools/ are the bench instruments and the
│                               capture/decode helpers; README.md is the bench itself.
│                               Never a PR gate
├── .claude/                    the shared Claude Code setup (docs/agents/skills.md):
│                               settings.json  validate.py  hooks/  rules/
│                               skills/ — vendored from mattpocock/skills, MIT
├── skills-lock.json            what the skills CLI installed into .claude/skills/
├── .github/                    pull_request_template.md  dependabot.yml (Actions only)
├── .github/workflows/          ci.yml (the 15-job gate)  nightly-fuzz.yml
│                               osv.yml — weekly dependency scan, advisory
│                               release.yml — a GitHub release from a vX.Y.Z tag
│                               hil.yml — self-hosted, advisory, no runner
│                               registered and no schedule
├── tools/                      format.sh  lint.sh  coverage.sh  sources.sh
│                               check_public_headers.py  check_deps.py  check_docs.py
│                               check_install.sh  sbom.py  cmake_deps.py (their shared parser)
│                               verify_gates.sh  cppcheck-suppressions.txt
│                               osv_query.py (the weekly OSV scan, by commit)
│                               release_notes.py (release.yml's tag check and notes)
└── docs/                       this documentation set + decisions/ + agents/ (how the
                                Claude Code skills map onto it)
```

CMake is fully target-based: no `include_directories()`, no global
`add_compile_options()`. Warnings and sanitizers are applied via
`smply_internal_options` — an `INTERFACE` target linked `PRIVATE` by smply's own
targets, so consumers never inherit them. Install/export produces
`smply::smply`, `smply::util`, `smply::transport_common` and `smply::asyncutil` via
`smplyConfig.cmake`; which targets ship and why each other one does not is
[ADR-0016](decisions/ADR-0016-installed-package-and-versioning.md). Both
`transports/common/` and `transports/serial/` ship under that third target —
a directory rather than a target of its own, which keeps ADR-0016's list intact
([ADR-0017](decisions/ADR-0017-serial-framing-placement.md)).

## 11. Known limitations

* Groups other than OS, image, statistics and settings are not implemented.
* **Statistics and settings have not met a device.** Both are traced to
  Zephyr's source (protocol-notes §10, §11) and tested over `FakeTransport` in
  both CBOR encodings, but the bench peer builds neither group.
* SMP v1 by default; v2 opt-in (protocol-notes §9 A1).
* One outstanding request; no pipelining (A10).
* Encrypted MCUboot images are not supported end-to-end (A13).
* **Image ≥ 1** is updated like image 0, and several images of one device
  go in one update with one reset (`start()` over an `ImageTarget` list,
  ADR-0021). Both are exercised against a two-image `ServerSimulator`,
  including an image the device commits itself. Confirming image ≥ 1 from
  smply needs the device's `CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_IMAGE_*`
  (protocol-notes A27). One device per update: several devices need a
  coordinator smply does not have. None of it has run against a multi-image
  device.
* **Serial: a reference adapter, run on one device.**
  `transports/serial/` implements MCUmgr's console encapsulation in both
  directions. `transports/serial_port/` opens a port (POSIX `termios`, or
  Win32) and implements `Transport` over it. CI runs it against a
  pseudo-terminal only; the Win32 half has run whole updates against the
  BL54L15 bench over its console (Zephyr's shell transport), and nothing else
  (ADR-0017, ADR-0020). Raw UART (`CONFIG_MCUMGR_TRANSPORT_RAW_UART`) is not
  implemented; it needs no framing, only a port.
* **Over serial the device keeps four bytes of framing per message**
  (protocol-notes A25), so it accepts `buf_size − 4`. The adapter reports them
  from `Transport::message_overhead()` and the core subtracts them
  (ADR-0024).
* The core does not manage connections; reconnection is the application's job.
  A dropped link completes the upload with `Disconnected` and keeps the session,
  so `ImageManagement::resume()` can continue it once the application has
  rebound the transport.

## 12. Planned future extensions

Ordered by expected value, none scheduled: FS (group 8) and Shell (group 9) · real transfer
telemetry in `UpdateReport` — bytes actually sent, retries, restarts · raw-UART
transport · UDP transport · SMP v2 by default once the fleet supports it ·
request pipelining driven by `buf_count` (O3) · `std::error_code` interop for
the error model · a C ABI shim.
