# Public API

Everything lives in namespace `smply`. Baseline **C++20**
([ADR-0001](decisions/ADR-0001-cpp-standard.md)).

Every section here describes a shipped header, and must match that header. If
you change a header, change its section here in the same commit
([ADR-0013](decisions/ADR-0013-living-documentation.md)).

**The declarations below are abridged.** They show each type's members and each
function's parameters, return type and `noexcept`. What they leave to the
header: `[[nodiscard]]`, which is on every function returning a `Result`, a
handle or a value; deleted copy and move operations; and defaulted
`operator==`. The header is the exact declaration and its `///` comments are
the full contract.

**Scope: `include/smply/`, plus the installed transport headers**
([ADR-0016](decisions/ADR-0016-installed-package-and-versioning.md)):

* `include/smply/` — what an **application** uses. Documented below, header by
  header.
* `transports/common/` and `transports/serial/` — what an **adapter author**
  uses. Part of the installed package, therefore part of the promised surface,
  and documented below in their own section.
* `transports/winrt_ble/` — the reference adapter. **Not** installed, not
  promised, and documented at its declarations plus [`design.md`](design.md)
  §10. `WinRtBleTransport`'s absence below is a decision, not an omission: it
  is an example of implementing `Transport`, not a second `Transport` to
  program against.
* `support/` — `minicbor`, `dfu_app` and `dfu_package`, shared by the tests
  and the examples and part of neither. Not installed, not promised.
  `dfu_package`'s `read_package()` is described in
  [`multi-image.md`](multi-image.md).

| Header | Target |
| ------ | ------ |
| `group.hpp` · `result.hpp` · `error.hpp` · `clock.hpp` · `bytes.hpp` · `limits.hpp` · `version.hpp` | `smply::smply` |
| `smp/header.hpp` · `transport.hpp` · `smp_client.hpp` | `smply::smply` |
| `groups/os.hpp` · `groups/image.hpp` · `groups/image_upload.hpp` | `smply::smply` |
| `groups/statistics.hpp` · `groups/settings.hpp` | `smply::smply` |
| `image_source.hpp` · `mcuboot_image.hpp` | `smply::smply` |
| `dfu/firmware_updater.hpp` | `smply::smply` |
| `util/dispatcher.hpp` | `smply::util`, a separate target the core does not link |
| `async/task.hpp` · `async/future.hpp` | `smply::asyncutil`, header-only; a separate target the core does not link (ADR-0019) |
| `transports/common/*.hpp`, `transports/serial/*.hpp` | `smply::transport_common`, header-only |

---

## `smply/group.hpp`

`Group` is core vocabulary rather than an SMP-header detail: the error model
needs it (an SMP v2 code is only meaningful against its group), and so do the
group clients and the request router. `smply/smp/header.hpp` includes it.

```cpp
namespace smply {

// Open by design: any 16-bit value is legal on the wire and round-trips
// unchanged, so an unknown or vendor group is never rejected.
enum class Group : std::uint16_t {
    Os = 0, Image = 1, Stat = 2, Settings = 3, Log = 4, Crash = 5, Split = 6,
    Run = 7, Fs = 8, Shell = 9, Enumeration = 10, Transport = 11,
    ZephyrBasic = 63, PerUser = 64,
};

constexpr std::uint16_t to_underlying(Group) noexcept;
constexpr bool          is_user_defined(Group) noexcept;   // >= PerUser
const char*             group_name(Group) noexcept;        // "unknown" if unnamed

} // namespace smply
```

## `smply/result.hpp`, `smply/error.hpp`

```cpp
namespace smply {

enum class ErrorCode : std::uint16_t {
    Ok = 0,
    InvalidArgument,        // caller misuse: bad size, null source, bad state
    InvalidState,           // operation not legal in the current state
    MalformedMessage,       // SMP header/framing violated
    UnsupportedSmpVersion,  // version bits 0b10 / 0b11
    MessageTooLarge,        // exceeds a configured limit
    CborEncode,
    CborDecode,
    ProtocolError,          // MCUmgr rc / err — see Error::mgmt
    UnexpectedResponse,     // seq/group/command mismatch
    Timeout,
    Cancelled,
    TransportError,
    TransportBusy,          // retry when the transport drains
    Disconnected,
    ImageMismatch,          // device content != what we uploaded
    UpdateFailed,           // DFU state machine terminal failure
    UpdateRefused,          // refused before anything was sent; UpdateReport::refusal
    Internal,
};

// Never allocates: the zero-cost path for logging.
std::string_view to_string(ErrorCode) noexcept;

// The SMP-level codes, mcumgr_err_t (protocol-notes §3, S5). Carried by a
// FLAT rc only -- a group-scoped rc of the same number means something else.
enum class SmpError : std::uint16_t {
    Ok = 0, Unknown = 1, NoMemory = 2, InvalidArgument = 3, TimedOut = 4,
    NoEntry = 5, BadState = 6, ResponseTooLarge = 7,
    NotSupported = 8,        // the command is not built into this firmware
    Corrupt = 9,
    Busy = 10,               // a reset may be retried with force
    AccessDenied = 11, VersionTooOld = 12, VersionTooNew = 13,
    BridgeUnavailable = 14,
    PerUser = 256,
};

// Device-reported error, both SMP v1 and v2 shapes (protocol-notes §3).
struct MgmtError {
    Group         group{Group::Os}; // only meaningful when group_scoped
    std::uint16_t rc{};             // group-scoped (v2) or mcumgr_err_t (v1)
    bool          group_scoped{};   // true => rc must be read against `group`

    // Named factories, so the flag cannot be set inconsistently with the shape.
    static constexpr MgmtError smp(std::uint16_t rc) noexcept;              // v1 flat
    static constexpr MgmtError scoped(Group, std::uint16_t rc) noexcept;    // v2
    friend constexpr bool operator==(const MgmtError&, const MgmtError&) noexcept = default;
};

class Error {
public:
    Error() noexcept = default;                            // ErrorCode::Ok
    explicit Error(ErrorCode, const char* where = nullptr) noexcept;
    Error(ErrorCode, MgmtError, const char* where = nullptr) noexcept;

    ErrorCode                       code()   const noexcept;
    const std::optional<MgmtError>& mgmt()   const noexcept;
    std::string_view                reason() const noexcept; // device "rsn", may be empty
    const char*                     where()  const noexcept; // static site tag, for logs
    const std::error_code&          os_error() const noexcept; // OS diagnostic; empty if none
    bool                            failed() const noexcept; // code() != Ok

    Error&  with_reason(std::string) &;
    Error&& with_reason(std::string) &&;   // for `return Error{...}.with_reason(...)`
    Error&  with_os_error(std::error_code) & noexcept;
    Error&& with_os_error(std::error_code) && noexcept;

    // Compares code, mgmt and reason. `where` and `os_error` are excluded: they
    // are diagnostics, not part of the error's identity.
    friend bool operator==(const Error&, const Error&) noexcept;
};

// nullopt unless the device reported a FLAT rc, so a group-scoped code can
// never be mistaken for an SMP-level one:
//     if (smp_error(e) == SmpError::NotSupported) { /* fall back */ }
std::optional<SmpError> smp_error(const Error&) noexcept;

std::string to_string(const Error&);   // diagnostics only, never for control flow
```

**The OS diagnostic** (`os_error()`, [ADR-0026](decisions/ADR-0026-os-diagnostic-on-error.md))
is the operating system's own number behind a transport failure: `errno`
(`std::generic_category()`), `GetLastError()` (`std::system_category()`) or a
WinRT `HRESULT` (`smply::transport::hresult_category()`). Only a transport
adapter sets it; the core never sets or reads it and passes a transport's
`Error` on with it intact. It is empty for every error the core raises, and for
an adapter failure with no OS number behind it. Read it for logs and bug
reports, and switch on `code()`.

```cpp
// std::expected where the standard library has it, otherwise an API-compatible
// subset (ADR-0002). Use only the common subset: has_value/operator bool,
// operator*, operator->, error(), value_or. There is deliberately no value().
template <class T, class E> using expected   = /* std:: or smply's own */;
template <class E>          using unexpected = /* ditto */;
template <class T>          using Result     = expected<T, Error>;

// How every asynchronous operation reports its outcome. Invoked exactly once.
// Callback<void> is the form for an operation with no value but a failure to
// report. Whatever it captures must outlive the SmpClient (see below).
template <class T>          using Callback   = std::function<void(Result<T>)>;

// Builds the failure state, so call sites never name the backing.
unexpected<Error> fail(Error) noexcept;
unexpected<Error> fail(ErrorCode, const char* where = nullptr) noexcept;

} // namespace smply
```

Under the C++20 baseline `std::expected` does not exist, so `Result` is always
smply's own there. The `linux-gcc-cxx23-std-expected` CI job builds the same
tests against the standard type; `SMPLY_USING_STD_EXPECTED` says which is in
use.

## `smply/clock.hpp`, `smply/bytes.hpp`

```cpp
namespace smply {

using Duration  = std::chrono::milliseconds;
using TimePoint = std::chrono::steady_clock::time_point;

class Clock {                       // injectable; tests use ManualClock
public:
    virtual ~Clock() = default;
    // Must be monotonic: successive calls never decrease.
    virtual TimePoint now() const noexcept = 0;
};
const Clock& system_clock() noexcept;   // static storage duration

using ConstBytes = std::span<const std::byte>;
using MutBytes   = std::span<std::byte>;

// NB: two distinct SHA-256 values appear in MCUmgr and must not be confused --
// the upload "sha" (whole file) and image-state "hash" (IMAGE_TLV_SHA256, over
// header and body only). See protocol-notes §7.
using Hash       = std::array<std::byte, 32>;

} // namespace smply
```

## `smply/limits.hpp`

The defensive bounds from [`architecture.md`](architecture.md) §9, as named
constants in `namespace smply::limits`. **The header carries the values**; they
are grouped here so the whole defensive surface can be reviewed at once.

| Bounds | Constants |
| ------ | --------- |
| Framing and buffering | `kMaxSmpPayload` · `kMaxAssemblyBuffer` · `kMaxCborNesting` |
| Request lifecycle | `kMaxInFlight` · `kMaxRetiredSeqs` · `kDefaultTimeout` |
| What a device may say | `kMaxImages` · `kMaxSlotsPerImage` · `kMaxVersionStringLength` · `kMaxImageHashLength` · `kMaxReasonLength` · `kMaxEchoLength` · `kMaxBootloaderNameLength` · `kMaxStatisticsNameLength` · `kMaxStatisticsGroups` · `kMaxStatisticsFields` |
| Settings | `kMaxSettingNameLength` · `kMaxSettingValueLength` |
| Image files | `kMaxImageSize` · `kMaxImageTlvs` |
| Upload | `kUploadChunkMin` · `kUploadChunkMax` · `kDefaultSmpMessageBudget` · `kMaxChunkRetries` · `kMaxUploadRestarts` · `kMaxNoProgress` · `kFirstChunkTimeout` · `kFinalChunkTimeout` · `kEraseTimeout` |

These are defaults: `SmpClientConfig` and `UploadOptions` override the ones that
belong to an instance. The rest are hard bounds on what smply will accept.

## `smply/version.hpp`

Generated at configure time from `project(VERSION)` in `CMakeLists.txt`, and
installed with the package.

```cpp
#define SMPLY_VERSION_MAJOR  /* e.g. 0 */
#define SMPLY_VERSION_MINOR  /* e.g. 2 */
#define SMPLY_VERSION_PATCH  /* e.g. 0 */
#define SMPLY_VERSION_STRING /* e.g. "0.2.0" */

namespace smply {
// The version of the library this program is linked against. Comparing it
// with SMPLY_VERSION_STRING detects a header/library mismatch at run time.
const char* version() noexcept;   // static storage duration
}
```

The macros are the version the program was *compiled* against, for `#if`
checks; `version()` is the one it *runs* against. The versioning policy is
[ADR-0016](decisions/ADR-0016-installed-package-and-versioning.md) and
[`CHANGELOG.md`](../CHANGELOG.md).

## `smply/smp/header.hpp`

```cpp
namespace smply {

enum class Operation : std::uint8_t {
    Read = 0, ReadResponse = 1, Write = 2, WriteResponse = 3,
};
enum class Version : std::uint8_t { V1 = 0, V2 = 1 };  // 0b10/0b11 are reserved

// Group comes from smply/group.hpp, which this header includes.

inline constexpr std::size_t kHeaderSize = 8;
inline constexpr std::uint32_t kMaxEncodableLength = 0xFFFF;

struct Header {
    Operation     op{};
    Version       version{Version::V1};
    std::uint8_t  flags{};      // undefined by the spec; unknown bits preserved
    std::uint16_t length{};     // payload size, EXCLUDING this header
    Group         group{};
    std::uint8_t  seq{};        // wraps at 8 bits; a response echoes it
    std::uint8_t  command{};

    // Bytes of the whole message: kHeaderSize + length. This relationship is
    // what lets a byte stream be split into messages without transport
    // framing (ADR-0006).
    constexpr std::size_t total_size() const noexcept;

    friend constexpr bool operator==(const Header&, const Header&) noexcept = default;
};

// Total function: every Header encodes. Reserved bits are always written zero.
std::array<std::byte, kHeaderSize> encode(const Header&) noexcept;

// Rejects set reserved bits and op > 3 (MalformedMessage) and the reserved
// versions 0b10/0b11 (UnsupportedSmpVersion). Deliberately does NOT validate
// `length`: bounds belong to the reassembler, the only component that knows
// the configured limit.
Result<Header> decode_header(std::span<const std::byte, kHeaderSize>) noexcept;
Result<Header> decode_header(ConstBytes) noexcept;   // short buffer => Malformed

constexpr bool      is_response(Operation) noexcept;
// The response operation a device must use when answering this request.
// Correlation compares against it, so a Read cannot be answered by a
// WriteResponse (ADR-0010). An operation that is already a response is
// returned unchanged.
constexpr Operation response_to(Operation request) noexcept;

const char* operation_name(Operation) noexcept;

} // namespace smply
```

## `smply/transport.hpp` — the transport contract

```cpp
namespace smply {

// Implemented by the CORE; called by the transport. All three methods must be
// invoked on the client context (architecture §5). No callback may be issued
// after on_disconnected().
class TransportListener {
public:
    virtual ~TransportListener() = default;

    // Arbitrary inbound chunk. `bytes` is borrowed for the duration of the call.
    virtual void on_bytes(ConstBytes bytes) = 0;

    // Recoverable, operation-scoped transport failure; the link is still up.
    virtual void on_transport_error(Error) = 0;

    // The link is gone. Terminal for this transport instance.
    virtual void on_disconnected(Error) = 0;
};

// Implemented by adapters (WinRT BLE, UART, FakeTransport).
class Transport {
public:
    virtual ~Transport() = default;

    // Exactly ONE complete SMP message. The transport fragments as needed.
    // `message` is borrowed for the duration of the call — copy if you defer.
    // Returns TransportBusy when the caller should retry later, Disconnected
    // when the link is gone.
    [[nodiscard]] virtual Result<void> send(ConstBytes message) = 0;

    // Largest whole SMP message this transport can carry. 0 = unknown.
    // NOT the MTU: a message may span many transport fragments.
    virtual std::size_t max_message_size() const noexcept = 0;

    // Bytes the DEVICE's buffer keeps per message beyond the SMP message
    // (its framing, before it strips it). Taken off the device's buf_size when
    // an upload is sized, and off nothing else. The one defaulted member:
    // 0 suits BLE; the serial adapter returns 4 (ADR-0024, PN §9 A25).
    virtual std::size_t message_overhead() const noexcept { return 0; }

    // Exactly one listener; nullptr detaches. Called on the client context.
    virtual void set_listener(TransportListener*) noexcept = 0;

    // Synchronous, idempotent. After it returns no callback can fire, including
    // from a thread that was mid-delivery. Does NOT deliver on_disconnected():
    // the caller asked for this.
    virtual void close() noexcept = 0;
};

} // namespace smply
```

## `smply/smp_client.hpp`

```cpp
namespace smply {

struct SmpClientConfig {
    Version       smp_version        = Version::V1;              // protocol-notes §9 A1
    Duration      default_timeout    = limits::kDefaultTimeout;      // 5 s
    std::uint16_t max_smp_payload    = limits::kMaxSmpPayload;       // 8192
    std::size_t   max_assembly_bytes = limits::kMaxAssemblyBuffer;   // 16 KiB
    std::uint8_t  max_in_flight      = limits::kMaxInFlight;         // 1   (A10)
    std::uint8_t  max_retired_seqs   = limits::kMaxRetiredSeqs;      // 64
};

class RequestHandle {                 // generation-tagged; safe when stale
public:
    RequestHandle() = default;
    bool valid() const noexcept;
    explicit operator bool() const noexcept;
    friend bool operator==(const RequestHandle&, const RequestHandle&) noexcept = default;
};

// Raw response: the decoded header plus the CBOR payload, borrowed for the
// duration of the callback.
struct RawResponse { Header header; ConstBytes payload; };
using ResponseCallback = Callback<RawResponse>;   // same type, named for its role

struct RequestSpec {
    Operation    op{};
    Group        group{};
    std::uint8_t command{};
    ConstBytes   payload;                     // pre-encoded CBOR, borrowed for the call
    std::optional<Duration> timeout;          // else config.default_timeout
};

// Counters, so a test can assert a message was dropped for a named reason
// rather than silently mishandled.
struct SmpClientStats {
    std::uint64_t sent = 0, received = 0;
    std::uint64_t unmatched = 0;   // matched no request, live or retired
    std::uint64_t late = 0;        // answer to something already completed
    std::uint64_t mismatched = 0;  // seq matched, group/command/op did not
    std::uint64_t timeouts = 0, cancelled = 0;
    std::uint64_t malformed = 0;   // framing failure; terminal for the stream
};

class SmpClient final : private TransportListener {
public:
    // Every transport bound to a client -- this one and any later passed to
    // rebind_transport() -- must outlive it: the client detaches on destruction
    // and on rebind. Declare the transport first.
    SmpClient(Transport&, const Clock& = system_clock(), SmpClientConfig = {});

    SmpClient(const SmpClient&)            = delete;   // stable address:
    SmpClient(SmpClient&&)                 = delete;   // it is the transport's listener
    SmpClient& operator=(const SmpClient&) = delete;
    SmpClient& operator=(SmpClient&&)      = delete;

    // Completes every outstanding request with Cancelled before returning, so
    // no callback can fire after destruction. The one place a callback runs
    // outside poll() or on_bytes().
    ~SmpClient() override;

    // Returns an invalid handle when the request could not be attempted; the
    // callback then receives the reason on the next poll(). A callback is
    // never invoked from inside this call.
    RequestHandle request(const RequestSpec&, ResponseCallback);

    // Removes the request at once; its callback receives Cancelled on the next
    // poll(). A stale or already-completed handle is a no-op.
    void cancel(RequestHandle);

    // Queues work for the next poll(). This is what lets a layer above keep
    // the same promise: a management group that rejects an argument has no
    // request to attach the failure to, and without this would have to invoke
    // the callback inline. Drained by the destructor, so nothing is dropped.
    void defer(std::function<void()> work);

    // Drives deadlines and delivers deferred completions, then ticks every
    // FirmwareUpdater built over this client, with the same `now` and in the
    // order they were built (ADR-0027). Callbacks run inside it. Call from the
    // pump: it is the only poll an application calls.
    void poll(TimePoint now);

    // The earliest of the client's own deadlines and those of every updater
    // built over it. nullopt: nothing outstanding. TimePoint::min(): work is
    // ready now, so poll rather than wait.
    std::optional<TimePoint> next_deadline() const noexcept;

    // After the application re-establishes the link. Fails anything still
    // outstanding with Disconnected and resets reassembly.
    void rebind_transport(Transport&);

    bool        connected() const noexcept;   // false once the link drops

    // The bound transport's max_message_size(), or 0 if it has no opinion.
    // Only the client knows which transport is bound; upload chunk sizing
    // needs it (protocol-notes §8).
    std::size_t transport_max_message_size() const noexcept;
    // The bound transport's message_overhead() (ADR-0024); follows a rebind.
    std::size_t transport_message_overhead() const noexcept;
    std::size_t in_flight() const noexcept;

    const SmpClientStats&  stats()  const noexcept;
    const SmpClientConfig& config() const noexcept;
};

} // namespace smply
```

## `smply/groups/os.hpp`

```cpp
namespace smply {

// Callback<T> is declared in smply/result.hpp -- every group shares it:
//     template <class T> using Callback = std::function<void(Result<T>)>;

struct McumgrParameters {
    std::uint32_t buf_size  = 0;   // one SMP buffer, INCLUDING the 8-byte header
    std::uint32_t buf_count = 0;
};

// MCUboot's enum mcuboot_mode, by number (protocol-notes §7, S56). Unknown:
// no answer, -1, or a number outside the enum.
enum class McubootMode : std::int8_t {
    Unknown = -1, SingleSlot, SwapUsingScratch, UpgradeOnly, SwapUsingMove,
    DirectXip, DirectXipWithRevert, RamLoad, FirmwareLoader, SingleSlotRamLoad,
    SwapUsingOffset,
};
std::string_view to_string(McubootMode) noexcept;   // "swap-using-move", ...

struct BootloaderMode {
    McubootMode  mode = McubootMode::Unknown;
    std::int64_t raw_mode = -1;    // as sent, so a newer mode stays visible (A2)
    bool         no_downgrade = false;  // sent only when true
};

struct ResetOptions {
    bool force = false;            // sent as a CBOR bool, omitted when false (A15)
    std::optional<Duration> timeout;
};

class OsManagement {
public:
    explicit OsManagement(SmpClient&) noexcept;

    // The response means the request was accepted, NOT that the device has
    // restarted. Wait for a transport disconnect to learn that. A reset hook
    // may refuse; SmpError::Busy invites a retry with force.
    RequestHandle reset(const ResetOptions&, Callback<void>);
    RequestHandle reset(Callback<void>);

    // Optional command: a minimal server answers SmpError::NotSupported, which
    // is an ordinary ProtocolError here. Fall back to
    // limits::kDefaultSmpMessageBudget rather than failing.
    RequestHandle mcumgr_parameters(Callback<McumgrParameters>);

    // Rejects text longer than limits::kMaxEchoLength with InvalidArgument,
    // and a reply longer than that with CborDecode.
    RequestHandle echo(std::string_view, Callback<std::string>);

    // Bootloader information, command 8 (protocol-notes §5). Optional, like
    // mcumgr_parameters(): a device without it answers NotSupported. The name
    // is the empty query, bounded by limits::kMaxBootloaderNameLength; the mode
    // is the "mode" query. A bootloader that is not MCUboot has no answer to
    // it, an OS-group error (3) over SMP v2.
    RequestHandle bootloader_name(Callback<std::string>);
    RequestHandle bootloader_mode(Callback<BootloaderMode>);
};

} // namespace smply
```

## `smply/groups/image.hpp`

```cpp
namespace smply {

// ImageHash and ImageVersion are declared in smply/mcuboot_image.hpp, which
// this header includes; see that section.

struct ImageSlot {
    std::uint32_t image = 0;          // absent in the response => 0 (A9)
    std::uint32_t slot  = 0;          // 0 = primary, 1 = secondary
    std::string   version;            // raw, exactly as reported
    std::optional<ImageHash> hash;    // IMAGE_TLV_SHA -- NOT the upload "sha"
    bool bootable = false, pending = false, confirmed = false;
    bool active   = false, permanent = false;   // absent => false, and a
                                                // present false is ordinary
};

struct ImageState {
    std::vector<ImageSlot> slots;               // empty is a valid answer
    std::optional<std::int32_t> split_status;

    const ImageSlot* active_slot(std::uint32_t image = 0) const noexcept;
    const ImageSlot* secondary(std::uint32_t image = 0) const noexcept;  // the
                                 // reported slot of that image that is not
                                 // active; nullptr once it has been erased
    const ImageSlot* find_by_hash(const ImageHash&) const noexcept;
};

struct SetStateRequest { std::optional<ImageHash> hash; bool confirm = false; };

struct EraseOptions {
    std::optional<std::uint32_t> slot;      // absent => the device chooses
    std::optional<Duration> timeout;        // absent => limits::kEraseTimeout
};

struct SlotDescriptor {
    std::uint32_t slot = 0;
    std::optional<std::uint32_t> size;             // absent iff open_error
    std::optional<std::uint32_t> upload_image_id;
    std::optional<std::int32_t>  open_error;       // the device's per-slot "rc"
};
struct ImageSlotsInfo { std::uint32_t image = 0; std::vector<SlotDescriptor> slots;
                        std::optional<std::uint32_t> max_image_size; };
struct SlotInfo      { std::vector<ImageSlotsInfo> images; };

// img_mgmt_err_code_t (protocol-notes §3). Group-scoped: an image rc of 3 is
// NoImage, while an SMP rc of 3 is SmpError::InvalidArgument.
enum class ImageError : std::uint16_t {
    Ok = 0, Unknown = 1, FlashConfigQueryFail = 2, NoImage = 3, NoTlvs = 4,
    InvalidTlv = 5, TlvMultipleHashesFound = 6, TlvInvalidSize = 7,
    HashNotFound = 8, NoFreeSlot = 9, FlashOpenFailed = 10, FlashReadFailed = 11,
    FlashWriteFailed = 12, FlashEraseFailed = 13, InvalidSlot = 14,
    NoFreeMemory = 15, FlashContextAlreadySet = 16, FlashContextNotSet = 17,
    FlashAreaDeviceNull = 18, InvalidPageOffset = 19, InvalidOffset = 20,
    InvalidLength = 21, InvalidImageHeader = 22, InvalidImageHeaderMagic = 23,
    InvalidHash = 24, InvalidFlashAddress = 25, VersionGetFailed = 26,
    CurrentVersionIsNewer = 27, ImageAlreadyPending = 28,
    InvalidImageVectorTable = 29, InvalidImageTooLarge = 30,
    InvalidImageDataOverrun = 31, ImageConfirmationDenied = 32,
    ImageSettingTestToActiveDenied = 33, ActiveSlotNotKnown = 34,
};

// nullopt unless the error is group-scoped AND the group is Image. Often
// nullopt even for a real image failure: over SMP v1 the server may translate
// the code onto mcumgr_err_t and drop the group (protocol-notes §9, A16), so
// check smp_error() too.
std::optional<ImageError> image_error(const Error&) noexcept;

class ImageManagement {
public:
    explicit ImageManagement(SmpClient&) noexcept;

    RequestHandle get_state(Callback<ImageState>);

    // Answers with the refreshed slot table. A request with neither hash nor
    // confirm is rejected with InvalidArgument -- the device cannot tell which
    // image is meant and answers ImageError::InvalidHash.
    RequestHandle set_state(const SetStateRequest&, Callback<ImageState>);

    // Carries limits::kEraseTimeout rather than the client's default: erase is
    // synchronous on the device and may take tens of seconds (A12).
    RequestHandle erase(const EraseOptions&, Callback<void>);
    RequestHandle erase(Callback<void>);

    // Optional command, and every field of the answer is optional too. A device
    // without it answers SmpError::NotSupported, which is not a failure (A8).
    RequestHandle get_slot_info(Callback<SlotInfo>);
};

} // namespace smply
```

Decoding bounds, all enforced before anything is copied or sized:
`limits::kMaxImages` entries in `images`, `limits::kMaxSlotsPerImage` in a
`slots` array, `limits::kMaxVersionStringLength` for a version string, and
`limits::kMaxImageHashLength` for a hash. Exceeding any of them, or a field of
the wrong type, is `ErrorCode::CborDecode`; an absent optional field never is.

### Upload

The upload's values are in `smply/groups/image_upload.hpp`, which
`groups/image.hpp` includes. Code that only builds options or reads results
does not need the SMP client.

```cpp
namespace smply {

// --- smply/groups/image_upload.hpp ---

struct UploadOptions {
    std::uint32_t image = 0;                 // sent on first packets only (protocol-notes §6)
    bool          upgrade_only = false;      // protocol-notes §9 A11 — off by default
    std::optional<Hash> sha;                 // computed from the source when absent
    std::uint32_t chunk_size = 0;            // 0 => negotiate (design §6)

    // The device's SMP buffer, from OsManagement::mcumgr_parameters(). The
    // CALLER fetches it: it belongs to the OS group, and NotSupported from
    // that command is a normal answer to fall back from (A8). Absent =>
    // limits::kDefaultSmpMessageBudget. A present zero is ignored.
    std::optional<std::uint32_t> server_buf_size;

    std::uint32_t max_chunk_retries = limits::kMaxChunkRetries;   // 3
    std::uint32_t max_restarts      = limits::kMaxUploadRestarts; // 2
    std::uint32_t max_no_progress   = limits::kMaxNoProgress;     // 3
    Duration first_chunk_timeout = limits::kFirstChunkTimeout;    // 30 s — A7
    Duration final_chunk_timeout = limits::kFinalChunkTimeout;    // 30 s — A19
    Duration chunk_timeout       = limits::kDefaultTimeout;       // 5 s
};

// `transferred` is the offset the DEVICE acknowledged, never what was sent, so
// it cannot overstate what was stored or move backwards.
struct UploadProgress { std::uint64_t transferred = 0, total = 0; };

struct UploadResult {
    std::uint64_t transferred = 0;
    bool already_present = false;  // the server completed a first packet with
                                   // its own already-present check (rule 9a)
                                   // before this session had moved a byte; a
                                   // re-sent first packet after a lost final
                                   // response (rule 9b) does not count
    std::optional<bool> match;     // absent on a device without the image check
                                   // (A6); a false fails with ImageMismatch
};

// Generation-tagged, like RequestHandle: once an upload ends the handle is
// inert forever. It holds no pointer to its ImageManagement, which is why the
// operations live there -- a handle that outlived its group would otherwise
// dangle instead of being an inert value.
class UploadHandle {
public:
    UploadHandle() = default;
    bool valid() const noexcept;
    explicit operator bool() const noexcept;
};

// Fires on every advance the device confirms, on the client context.
using ProgressCallback = std::function<void(UploadProgress)>;

// --- smply/groups/image.hpp ---

class ImageManagement {                     // upload half; see above for the rest
public:
    // `source` and this ImageManagement must both outlive the upload -- the
    // session lives here, not in the handle (ADR-0008).
    //
    // on_progress fires on every CONFIRMED advance, never on send. It may fire
    // once with everything: given a full sha, a device that already holds this
    // image answers the first packet with "complete" (protocol-notes §6 9a).
    //
    // on_done fires EXACTLY ONCE -- including on Disconnected, on cancel(), and
    // when this object is destroyed. A second upload while one runs is refused
    // with InvalidState.
    UploadHandle upload(ImageSource&, const UploadOptions&,
                        ProgressCallback on_progress, Callback<UploadResult> on_done);

    // A dropped link completes the upload with Disconnected but KEEPS the
    // session. Once the application has rebound the transport, this re-sends
    // the first packet with the same sha and continues from whatever offset the
    // device reports (§6 rule 6). Same contract as upload(): returns the handle
    // when the upload resumes and an invalid one when it cannot (a stale handle,
    // or a session that ended any other way), and on_done -- the callback for
    // THIS attempt -- fires exactly once, with InvalidState on refusal. The
    // callback given to upload() already fired, with Disconnected.
    UploadHandle resume(const UploadHandle&, Callback<UploadResult> on_done);

    void          cancel(const UploadHandle&) noexcept;   // Cancelled on next poll()
    std::uint64_t transferred(const UploadHandle&) const noexcept;
    bool          uploading(const UploadHandle&) const noexcept;

    // True when a dropped link suspended the upload, so resume() continues it;
    // already true inside the callback that reports the drop. False for every
    // other end, whatever the error code: an ImageSource read failing with
    // Disconnected ends the upload for good, because the device's link is up
    // and a resume could not read the source either.
    bool          resumable(const UploadHandle&) const noexcept;
};

} // namespace smply
```

`ImageManagement` is neither copyable nor movable, because an upload session
lives in it. Destroying it mid-upload cancels the outstanding request and
completes the callback with `Cancelled`, inline — the same exception
`~SmpClient` makes, and for the same reason: there is no later `poll()`.

## `smply/groups/statistics.hpp`

Group 2 ([`protocol-notes.md`](protocol-notes.md) §10).

```cpp
namespace smply {

struct StatisticsField {
    std::string   name;         // as the device reported it
    std::uint64_t value = 0;    // a Zephyr server sends 32 bits (A28)
};

struct StatisticsGroup {
    std::string                  name;
    std::vector<StatisticsField> fields;   // device order; names unique; may be empty
    const StatisticsField* find(std::string_view name) const noexcept;  // or nullptr
};

// stat_mgmt_err_code_t. Group-scoped: read it through statistics_error().
enum class StatisticsError : std::uint16_t {
    Ok = 0, Unknown = 1, InvalidGroup = 2,
    InvalidStatName = 3,    // what an unknown group actually arrives as (A29)
    InvalidStatSize = 4, WalkAborted = 5,
};

// nullopt unless the error is group-scoped AND the group is Stat. Over SMP v1
// the server usually translates the code and drops the group: an unknown group
// is then SmpError::NoEntry (A34).
std::optional<StatisticsError> statistics_error(const Error&) noexcept;

class StatisticsManagement {
public:
    explicit StatisticsManagement(SmpClient&) noexcept;

    // Names in the device's order. An empty list is a success.
    RequestHandle list_groups(Callback<std::vector<std::string>>);

    // Rejects an empty name, one over limits::kMaxStatisticsNameLength, or one
    // containing a NUL, with InvalidArgument (on the next poll). An unknown
    // group is an ordinary ProtocolError.
    RequestHandle read_group(std::string_view name, Callback<StatisticsGroup>);
};

} // namespace smply
```

Decoding bounds, enforced before anything is copied: `limits::kMaxStatisticsGroups`
names in a list, `limits::kMaxStatisticsFields` fields in a group, and
`limits::kMaxStatisticsNameLength` for every name. Exceeding one, a repeated
field name, a value that is not an unsigned integer, or a missing `stat_list`,
`name` or `fields` is `ErrorCode::CborDecode`. Unknown keys are ignored.

```cpp
smply::StatisticsManagement stats{client};
stats.list_groups([](smply::Result<std::vector<std::string>> names) { /* ... */ });
stats.read_group("smp_svr_stats", [](smply::Result<smply::StatisticsGroup> group) {
    if (group.has_value()) {
        if (const auto* ticks = group->find("ticks")) { /* ticks->value */ }
    }
});
```

## `smply/groups/settings.hpp`

Group 3 ([`protocol-notes.md`](protocol-notes.md) §11). **A value is bytes**:
its type and encoding belong to the device application, and smply neither
knows nor interprets them.

```cpp
namespace smply {

struct SettingValue {
    std::vector<std::byte>       value;     // exactly as sent; may be empty
    std::optional<std::uint32_t> max_size;  // the device's own limit, present only
                                            // when it lowered the read (A31)
};

struct SaveOptions {
    std::optional<Duration> timeout;        // absent => the client's default
};

// settings_mgmt_ret_code_t. Group-scoped: read it through settings_error().
enum class SettingsError : std::uint16_t {
    Ok = 0, Unknown = 1, KeyTooLong = 2, KeyNotFound = 3, ReadNotSupported = 4,
    RootKeyNotFound = 5, WriteNotSupported = 6, DeleteNotSupported = 7,
    SaveNotSupported = 8, SaveFailedValueTooLongToRead = 9,
};

// nullopt unless the error is group-scoped AND the group is Settings -- an
// access hook may refuse with another group's code (A32). Over SMP v1 the
// server usually translates the code and drops the group (A34).
std::optional<SettingsError> settings_error(const Error&) noexcept;

class SettingsManagement {
public:
    explicit SettingsManagement(SmpClient&) noexcept;

    // Every name: non-empty, at most limits::kMaxSettingNameLength, no NUL --
    // else InvalidArgument on the next poll. The device's own limit is usually
    // lower and answers SettingsError::KeyTooLong.

    // Without max_size the device reads at most its VALUE_LEN (32 by default).
    RequestHandle read(std::string_view name, Callback<SettingValue>);
    // max_size in 1..limits::kMaxSettingValueLength; a longer reply is CborDecode.
    RequestHandle read(std::string_view name, std::uint32_t max_size, Callback<SettingValue>);
    // value at most limits::kMaxSettingValueLength bytes; not persisted until saved.
    RequestHandle write(std::string_view name, ConstBytes value, Callback<void>);
    RequestHandle erase(std::string_view name, Callback<void>);   // MCUmgr's "delete"
    RequestHandle commit(Callback<void>);
    RequestHandle load(Callback<void>);
    // A save writes storage and may garbage-collect a flash sector first, so
    // it alone takes a per-request timeout.
    RequestHandle save(const SaveOptions&, Callback<void>);                        // everything
    RequestHandle save(Callback<void>);
    RequestHandle save(std::string_view name, const SaveOptions&, Callback<void>);  // one subtree
    RequestHandle save(std::string_view name, Callback<void>);
};

} // namespace smply
```

| Method | Op | Cmd | Request |
| ------ | -- | --- | ------- |
| `read` | read | 0 | `{"name", "max_size"?}` |
| `write` | write | 0 | `{"name", "val"}` |
| `erase` | write | 1 | `{"name"}` |
| `commit` | write | 2 | `{}` |
| `load` | read | 3 | `{}` |
| `save` | write | 3 | `{}` or `{"name"}` |

```cpp
smply::SettingsManagement settings{client};
const std::array<std::byte, 2> level{std::byte{0x10}, std::byte{0x00}};  // the app's encoding
settings.write("app/level", level, [&](smply::Result<void> written) {
    if (written.has_value()) {
        settings.save("app", [](smply::Result<void>) { /* persisted */ });
    }
});
```

## `smply/image_source.hpp`

Where the firmware bytes come from. smply never opens a file: the application
implements two functions, which keeps the core free of file I/O, of paths and of
a platform.

```cpp
namespace smply {

class ImageSource {
public:
    virtual ~ImageSource() = default;
    virtual std::uint64_t size() const noexcept = 0;

    // Reads into `out` at `offset`, returning the count. Must be out.size()
    // unless the read reached the end; at or past the end, 0.
    //
    // A short read anywhere else is a broken source, and smply reports it as
    // InvalidArgument rather than looping -- a source returning one byte per
    // call would otherwise turn a 16 MiB hash into 16 million calls.
    //
    // Implementations must accept any offset order: the header parse reads the
    // front, the TLV scan seeks near the back and forwards again.
    virtual Result<std::size_t> read(std::uint64_t offset, MutBytes out) = 0;
};

class MemoryImageSource final : public ImageSource {   // borrows the span
public:
    explicit MemoryImageSource(ConstBytes) noexcept;
    std::uint64_t size() const noexcept override;
    Result<std::size_t> read(std::uint64_t, MutBytes) override;   // never fails
};

} // namespace smply
```

## `smply/mcuboot_image.hpp`

The two values a device reports about an image, and the three narrow exceptions
to treating the image as opaque
([ADR-0009](decisions/ADR-0009-mcuboot-boundary.md)). smply does **not** verify
signatures, decrypt, evaluate dependency TLVs or reimplement swap logic — **a
successful smply update is not an authenticity statement**
([`security.md`](security.md) §1).

```cpp
namespace smply {

// A hash as the DEVICE reports it: MCUboot's IMAGE_TLV_SHA over header + body.
// IMAGE_SHA_LEN is 32, or 64 for a SHA-512 bootloader, so the length is carried
// rather than assumed (protocol-notes §6). Distinct from `Hash`, which is the
// 32-byte upload `sha` over the whole file -- different types so the two cannot
// be swapped by accident (protocol-notes §7).
class ImageHash {
public:
    ImageHash() = default;                              // empty
    static Result<ImageHash> from(ConstBytes) noexcept; // rejects empty or > 64
    static ImageHash        from(const Hash&) noexcept; // the 32-byte case
    ConstBytes  bytes() const noexcept;
    std::size_t size()  const noexcept;
    bool        empty() const noexcept;
    friend bool operator==(const ImageHash&, const ImageHash&) noexcept;
};

struct ImageVersion {
    std::uint8_t major{}, minor{}; std::uint16_t revision{}; std::uint32_t build{};
    // Accepts "1.2.3", the device's "1.2.3.4" and imgtool's "1.2.3+4".
    // Fails with InvalidArgument -- including on the "<???>" a device sends
    // when it cannot format a version at all.
    static Result<ImageVersion> parse(std::string_view);
    std::string to_string() const;   // the device's form: "1.2.3" or "1.2.3.4"
};

inline constexpr std::uint32_t kMcubootImageMagic   = 0x96F3B83D;
inline constexpr std::uint32_t kMcubootImageMagicV1 = 0x96F3B83C;  // too old to use
inline constexpr std::size_t   kMcubootHeaderSize   = 32;

struct McubootImageInfo {
    std::uint32_t header_size = 0;         // ih_hdr_size, >= 32
    std::uint32_t image_size  = 0;         // ih_img_size, excludes the header
    std::uint32_t protected_tlv_size = 0;  // includes that area's own 4-byte header
    std::uint32_t flags = 0;               // verbatim; unknown bits are kept
    ImageVersion  version;                 // ih_ver
    bool          encrypted = false;       // IMAGE_F_ENCRYPTED_AES128|AES256
};

// Field by field from the span -- never a struct cast. Fails with
// InvalidArgument for a short span, a wrong magic (an unsigned zephyr.bin is
// the usual cause), an ih_hdr_size below 32, or a declared size above
// limits::kMaxImageSize.
Result<McubootImageInfo> parse_mcuboot_header(ConstBytes first_32_bytes);

// SHA-256 of the WHOLE FILE: the MCUmgr upload `sha`. Streams a few KiB at a
// time. NOT the image-state hash -- see protocol-notes §7.
Result<Hash> sha256(ImageSource&);

// The image-hash TLV (IMAGE_TLV_SHA256/384/512), for correlating this file with
// a device slot: the result compares directly with ImageSlot::hash.
//
// nullopt means there is no hash TLV, which is a normal answer -- as is an
// encrypted image, which is not scanned at all because the flashed bytes differ
// from the file's (A13). MalformedMessage for a structurally broken TLV area:
// a length overrunning the area, a protected size disagreeing with its own
// header, an area past the end of the file, more than limits::kMaxImageTlvs
// entries, or two hash TLVs.
Result<std::optional<ImageHash>> find_image_tlv_hash(ImageSource&,
                                                     const McubootImageInfo&);

} // namespace smply
```

## `smply/dfu/firmware_updater.hpp`

```cpp
namespace smply {

// TestThenConfirm stops after the trial boot and asks; ConfirmImmediately
// runs the same sequence and confirms without asking (ADR-0014).
enum class UpdateMode : std::uint8_t { TestThenConfirm, ConfirmImmediately, UploadOnly };

enum class UpdateState : std::uint8_t {
    Idle, QueryingParameters, QueryingBootloader, InspectingImages, Planning, Uploading,
    VerifyingUpload, MarkingForTest, Resetting, AwaitingDisconnect,
    AwaitingReconnect, VerifyingBooted, AwaitingDeviceApply, AwaitingConfirmation,
    Confirming, VerifyingConfirmed, AwaitingDeviceCommit, Completed, Failed, Cancelled,
};
std::string_view to_string(UpdateState) noexcept;
constexpr bool   is_terminal(UpdateState) noexcept;

// Who commits an image once it is in place (ADR-0021). Device: smply stages
// and marks it, waits for the device to run it on trial, confirms the Client
// images, then waits for the device to commit it (ADR-0022,
// docs/multi-image.md). smply never confirms it.
enum class CommitBy : std::uint8_t { Client, Device };

// Where UpdateReport::bootloader_mode came from (ADR-0025): the device's
// answer, the plan's fallback, or neither.
enum class ModeSource : std::uint8_t { Reported, Supplied, Assumed };

// Why an update was refused before anything was sent (ADR-0025). The update
// ends with ErrorCode::UpdateRefused and the device is untouched.
//   RevertUnavailable      upgrade-only, and the plan did not allow_no_revert;
//                          never under UploadOnly, which promises no trial
//   Downgrade              the device prevents downgrades; the image is older
//   UnsupportedMode        single slot, firmware loader, RAM load, single-slot
//                          RAM load: an update path smply does not have
//   MultiImageUnsupported  several images on a direct-XIP device
enum class Refusal : std::uint8_t {
    RevertUnavailable, Downgrade, UnsupportedMode, MultiImageUnsupported };
std::string_view to_string(Refusal) noexcept;

struct ImageTarget {                  // one image of a multi-image update
    std::uint32_t image = 0;
    ImageSource*  source = nullptr;   // not owned; outlives the update
    CommitBy      commit = CommitBy::Client;
    // Direct-XIP: the same image linked for the secondary slot (2n + 1), with
    // `source` the primary slot's build. The one for the slot the device is
    // not running is sent; either build already in its own slot counts as
    // present. InvalidArgument, before anything is sent, on a device that
    // does not report direct-XIP (ADR-0025).
    ImageSource*  secondary_source = nullptr;
};

struct UpdatePlan {
    UpdateMode    mode  = UpdateMode::TestThenConfirm;
    // Used only when the device does not report a mode: no command, no answer,
    // -1, or a number smply does not know. A reported mode always wins.
    std::optional<McubootMode> fallback_mode;
    // Accept an update the bootloader cannot revert: without it, an
    // upgrade-only or direct-XIP-without-revert device is refused
    // (Refusal::RevertUnavailable). With it the image is permanent once
    // booted, and nothing asks for a confirm. Direct-XIP without revert sends
    // no set-state: upload, reset, then the running slot must hold the image.
    bool          allow_no_revert = false;
    // With the device's no-downgrade flag: refuse an image whose
    // major.minor.revision is below the running one's (Refusal::Downgrade).
    // MCUboot's comparison; the build number never counts, equal passes.
    bool          check_downgrade = true;
    // For the single-image start(), upload.image is the image the whole update
    // works on: transferred, inspected, marked and confirmed (by hash). The
    // image-list start() replaces it with each target's image. Image >= 1
    // works; confirming it needs the device to allow it
    // (CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_IMAGE_*, protocol-notes
    // A27), and an image the device lacks fails the first packet (NoFreeSlot).
    UploadOptions upload{};
    // Skip the upload when the device already holds this image (by TLV hash).
    bool          skip_if_already_present = true;
    // Grace period between a reset being accepted and giving up on the link drop.
    Duration      disconnect_grace = std::chrono::seconds{10};
    // Hint passed to the application in ReconnectRequired.
    Duration      reconnect_hint   = std::chrono::seconds{3};
    // Device images: how long to wait for the device to apply them, and again
    // for it to commit them, and how often to read its state meanwhile (must be
    // positive). While the link is down the application's reconnect policy
    // bounds the wait instead.
    Duration      apply_timeout       = std::chrono::minutes{5};
    Duration      apply_poll_interval = std::chrono::seconds{2};
};

struct ImageReport {                  // one per target, in the order given
    std::uint32_t image = 0;
    CommitBy      commit = CommitBy::Client;
    ImageHash     target_hash;
    std::uint64_t bytes_transferred = 0;
    bool upload_skipped = false;
    // The global slot the device reported holding it in: the secondary, or
    // under direct-XIP whichever slot is not running (the file must be
    // linked for it).
    std::optional<std::uint32_t> upload_slot;
    bool rolled_back = false;         // Client: the old image booted instead
    bool applied = false;             // Device: the device runs it, on trial
    bool committed = false;           // Device: the device committed it
};

struct UpdateReport {                 // the summary fields cover every image
    UpdateState  final_state{};
    std::uint64_t bytes_transferred{};  // summed
    bool upload_skipped = false;    // the device already held every image
    std::optional<ImageHash> target_hash;  // the first image's
    std::optional<ImageState> final_device_state;
    std::optional<Error> cause;     // set iff the update failed
    bool rolled_back = false;       // the old image booted: a revert, or a
                                    // direct-XIP slot that did not win (§7)
    std::optional<std::uint32_t> upload_slot;  // the first image's
    bool revert_pending = false;    // a swap nobody confirmed; it will revert
    McubootMode bootloader_mode = McubootMode::Unknown;  // ADR-0025
    ModeSource  mode_source = ModeSource::Assumed;       // Unknown iff Assumed
    std::optional<Refusal> refusal;  // set iff cause is UpdateRefused
    std::vector<ImageReport> images;
};

// Exactly one of these per event. A variant, so a handler cannot read another
// kind's field, and std::visit fails to compile when a kind is not handled.
struct UpdateStateChanged   { UpdateState from{}, to{}; };
struct DisconnectExpected   {};                    // the reset was accepted
struct ReconnectRequired    { Duration hint{}; };  // UpdatePlan::reconnect_hint
struct ConfirmationRequired {};                    // ADR-0014
struct UpdateFinished       { Result<UpdateReport> result; };  // nothing follows
using UpdateEvent = std::variant<UpdateStateChanged, UploadProgress, DisconnectExpected,
                                 ReconnectRequired, ConfirmationRequired, UpdateFinished>;

// Combines lambdas into one std::visit visitor.
template<class... Handlers> struct overloaded : Handlers... { using Handlers::operator()...; };
template<class... Handlers> overloaded(Handlers...) -> overloaded<Handlers...>;

// Invoked for every event, on the client context.
using UpdateEventCallback = std::function<void(const UpdateEvent&)>;

class FirmwareUpdater {       // non-copyable, non-movable: callbacks capture it
public:
    FirmwareUpdater(SmpClient&, ImageManagement&, OsManagement&) noexcept;
    ~FirmwareUpdater();       // completes a running update with Cancelled

    // `source`, and whatever the callback captures, must outlive the update --
    // and outlive the client and both groups, all of which finish outstanding
    // work in their destructors.
    Result<void> start(ImageSource&, const UpdatePlan&, UpdateEventCallback);

    // Several images of one device, one reset (ADR-0021): each is staged in
    // order, the device is reset once, Client images are verified, Device
    // images are waited for, and only then are the Client images confirmed,
    // each by hash. InvalidArgument for an empty list, a null source, an image
    // given twice, upload.sha with more than one image, or a Device image with
    // a non-positive apply_poll_interval. The list is copied.
    Result<void> start(std::span<const ImageTarget>, const UpdatePlan&, UpdateEventCallback);

    // Approves the running image after ConfirmationRequired. InvalidState
    // unless the update is in AwaitingConfirmation (ADR-0014). The approval
    // is remembered: if the link or the answer is lost around the confirm,
    // a ReconnectRequired may follow, and the device is read again and
    // confirmed without a second ConfirmationRequired (ADR-0023).
    Result<void> confirm();

    void         cancel() noexcept;
    // No poll() and no next_deadline(): constructing the updater attaches it
    // to its client, whose poll() drives the reconnect grace, the apply poll
    // and the apply timeout, and whose next_deadline() includes them
    // (ADR-0027). The client must outlive the updater; a debug build asserts
    // it in ~SmpClient.

    // Called by the application after it has re-established the link and called
    // SmpClient::rebind_transport(). Legal only in AwaitingReconnect.
    Result<void> resume_after_reconnect();

    // Called by the application when a reconnect attempt has permanently failed.
    void reconnect_failed(Error);

    UpdateState  state() const noexcept;

    // The report as the update has written it so far. While it runs, the
    // per-image outcomes and the summaries derived from them are live;
    // final_state, target_hash and final_device_state stay default until the
    // update is terminal, and are filled just before UpdateFinished, whose
    // result is this same report. Fresh when start() accepts an update, kept
    // unchanged after the end.
    const UpdateReport& report() const noexcept;
};

} // namespace smply
```

## `smply/util/dispatcher.hpp` — adapter helper (not used by the core)

**Shipped in a separate target.** `libsmply` does not link it; adapters and
examples opt in with `target_link_libraries(... smply::util)`. That is what
ADR-0004's "the core does not depend on it" means in practice, and making it a
build rule rather than a convention is deliberate.

```cpp
namespace smply {

// Thread-safe MPSC queue of closures, drained on the client context. Transport
// adapters use it to marshal driver-thread callbacks (architecture §5).
class Dispatcher {
public:
    explicit Dispatcher(std::function<void()> on_wake = {});

    Dispatcher(const Dispatcher&) = delete;
    Dispatcher(Dispatcher&&) = delete;
    Dispatcher& operator=(const Dispatcher&) = delete;
    Dispatcher& operator=(Dispatcher&&) = delete;
    ~Dispatcher();                      // discards what is queued, like clear()

    void        post(std::function<void()> work);  // any thread
    std::size_t drain();                // client context only; returns count run
    void        clear() noexcept;
    std::size_t pending() const;        // diagnostics; racy by nature
};

} // namespace smply
```

Four behaviours a caller has to know, none of which the signatures show:

* **`drain()` takes the queue and runs it unlocked.** A closure may `post()`
  freely; what it posts runs on the **next** drain. So one `drain()` is one turn
  of the pump — a closure that reposts itself cannot starve `client.poll()`.
* **A re-entrant `drain()` returns 0 and runs nothing**, leaving the work for the
  outer call. Same answer `MessageAssembler` gives a re-entrant `feed()`
  (`design.md` §2).
* **`on_wake` runs inside `post()`, on the posting thread**, without the
  dispatcher's lock. Set an event or signal a condition variable; do not do work
  there, and do not block on the client context.
* **`clear()` and `~Dispatcher()` discard without running.** For teardown: the
  closures name a link that is going away.

---

## `smply/async/task.hpp`, `smply/async/future.hpp` — coroutines and futures (target `smply::asyncutil`)

**Header-only, installed, and not used by the core**
([ADR-0019](decisions/ADR-0019-async-adapters.md)). Both headers wrap the one
thing every smply operation has in common, its `Callback<T>`. Neither changes
the threading model: an operation is still started and completed on the pump
thread, and the application still pumps.

```cpp
namespace smply::async {

// --- task.hpp: for code ON the pump thread ---

// co_await yields the Result<T> the operation's callback receives. `start` is
// called once, when the coroutine awaits, with the callback to hand over:
//   co_await await_result<ImageState>([&](auto done) { images.get_state(std::move(done)); });
// The coroutine resumes INSIDE that callback -- where a callback chain would
// continue -- so it may start the next operation at once.
template<class T, class Start>
ResultAwaitable<T, std::decay_t<Start>> await_result(Start&& start);

// What await_result returns: an awaitable that holds `start` until the
// coroutine suspends, then calls it. Its state is shared with the callback, so
// a Task destroyed while suspended drops a late result instead of resuming a
// freed frame. Not constructed directly.
template<class T, class Start> class ResultAwaitable;

// A coroutine that starts eagerly and stays suspended at its end, so the result
// outlives the body. Move-only; destroying it destroys the coroutine, and an
// operation it was awaiting still completes with its result dropped. Awaitable
// from another Task.
template<class T = void>
class Task {
public:
    bool done() const noexcept;
    T    result();          // precondition done(); rethrows what escaped the body
};

// --- future.hpp: for code on ANOTHER thread ---

// Posts `start` through the dispatcher the pump drains, so the operation begins
// on the pump thread, and returns a future for its Result<T>. NEVER get() it on
// the pump thread: only that thread can complete it. A dispatcher cleared or
// destroyed before the work runs breaks the promise; get() then throws
// std::future_error.
template<class T, class Start>
std::future<Result<T>> post_for_future(Dispatcher& dispatcher, Start start);

} // namespace smply::async
```

A whole update step by step, read as the sequence it is. `FirmwareUpdater` is
still the component that knows the order; this shows the adapters, not a
replacement for it:

```cpp
smply::async::Task<void> read_then_upload(smply::ImageManagement& images,
                                          smply::ImageSource& firmware)
{
    using smply::async::await_result;
    const auto before = co_await await_result<smply::ImageState>(
        [&](auto done) { images.get_state(std::move(done)); });
    if (!before) co_return;

    const auto uploaded = co_await await_result<smply::UploadResult>([&](auto done) {
        static_cast<void>(images.upload(firmware, {}, {}, std::move(done)));
    });
    // ... inspect `uploaded`, then mark for test, reset, and so on.
}

smply::async::Task<void> task = read_then_upload(images, firmware);
while (!task.done()) {                     // the same pump as always
    dispatcher.drain();
    client.poll(std::chrono::steady_clock::now());
}
```

## `smply/run/` — the update run (target `smply::run`)

**Installed, and not used by the core**
([ADR-0027](decisions/ADR-0027-one-pump-and-the-installed-update-run.md)). It
drives one update from `start()` to its end:
- it notes events and acts on them only after the poll that raised them;
- it runs a reconnect episode per `ReconnectRequired`, and calls
  `rebind_transport()` before `resume_after_reconnect()`;
- it asks the application to approve the new image;
- it waits on the right deadline.

It is a separate target because `DispatcherWait` reads the steady clock and
waits on a condition variable; `UpdateRun` itself reads time only through
`UpdateWait`. It links `smply::smply` and `smply::util`. It runs on the client
context, the thread that calls `run()`. The worked example is under
[Representative usage](#portable-one-update-through-the-update-run).

```cpp
namespace smply {

// --- reconnect_policy.hpp: the backoff arithmetic, no policy ---
struct ReconnectSettings {
    Duration first_delay{};      // the wait before the first retry; doubles
    Duration max_delay{};        // the ceiling of the doubling
    unsigned max_attempts = 0;   // 0, the default: do not reconnect at all
};
class ReconnectPolicy {          // integer doubling, clamped; no floating point
public:
    ReconnectPolicy() = default;
    explicit ReconnectPolicy(ReconnectSettings) noexcept;
    const ReconnectSettings& settings() const noexcept;
    void     begin() noexcept;        // a new episode
    unsigned attempts() const noexcept;
    bool     exhausted() const noexcept;
    Duration next_delay() noexcept;   // counts an attempt
    void     succeeded() noexcept;    // back to the start
};

// --- update_run.hpp ---
class UpdateWait {               // the run's only source of time
public:
    virtual TimePoint now() = 0;
    // Until the deadline (none: a short idle wait), or until woken early.
    virtual void wait_until(std::optional<TimePoint> deadline) = 0;
    virtual void sleep_for(Duration delay) = 0;     // the reconnect delay
};

struct ReconnectAttempt { unsigned number; unsigned max_attempts; Duration waited; };
class LinkAttempt {              // what open_link answers
public:
    static LinkAttempt opened(Transport& link);     // rebind and resume
    static LinkAttempt retry();                     // not yet: the policy decides
    static LinkAttempt retry(Error why);            // ... and the reason, kept
    static LinkAttempt give_up(Error why);          // stop now
};
enum class Approval { Confirm, Stop };              // Stop: left to revert

struct UpdateRunHooks {
    std::function<LinkAttempt(const ReconnectAttempt&)> open_link;
    std::function<Approval()>                           approve;
    std::function<void(const UpdateEvent&)>             observe;  // optional
};
struct UpdateRunSettings {
    ReconnectSettings       reconnect{};       // no reconnect unless chosen
    std::optional<Duration> overall_timeout;   // from each run() call
    Error unreachable{ErrorCode::Disconnected, "could not reconnect"};
};
enum class RunEnd { Finished, Refused, StoppedBeforeConfirm, TimedOut };
struct UpdateRunOutcome {
    RunEnd end = RunEnd::Finished;
    Result<UpdateReport> result;       // Finished: the updater's; else why
    bool gave_up_reconnecting = false;
};

class UpdateRun {                 // not copyable or movable
public:
    UpdateRun(SmpClient&, FirmwareUpdater&, UpdateWait&,
              UpdateRunSettings, UpdateRunHooks);
    UpdateRunOutcome run(ImageSource&, const UpdatePlan&);              // starts
    UpdateRunOutcome run(std::span<const ImageTarget>, const UpdatePlan&);
    UpdateRunOutcome run();       // carries on after StoppedBeforeConfirm or TimedOut
};

// --- dispatcher_wait.hpp: the real wait ---
class DispatcherWait final : public UpdateWait {
public:
    std::function<void()> waker() const;        // build the Dispatcher with it
    void deliver_from(Dispatcher&) noexcept;    // drained after every wake
};

} // namespace smply
```

**The library ships no reconnect numbers.** `ReconnectSettings{}` means no
reconnect, so an application that chose nothing gives up at the first
`ReconnectRequired`, and `gave_up_reconnecting` says so. `max_attempts`
multiplied by `max_delay` is the ceiling on waiting for a device that is never
coming back: choose it. The repository's tools use 500 ms doubling to 8 s, six
attempts, from `support/dfu_app/bench_reconnect.hpp`, which records what one
bench measured and why those numbers pace nothing on WinRT.

## `transports/` — the adapter surface (target `smply::transport_common`)

**Header-only, and installed.** An adapter links
`smply::transport_common` and writes `#include "common/ble_framing.hpp"` or
`#include "serial/serial_framing.hpp"` — the same spelling in this tree and out
of an install prefix, where the headers land under
`<prefix>/include/smply/transports/`. **That spelling is the contract**, so
renaming either directory is a breaking change.

Two directories, one target. `common/` is what every adapter or every BLE
adapter needs; `serial/` is MCUmgr's console framing. They ship together
because a directory is not a compatibility promise the way a target is:
[ADR-0016](decisions/ADR-0016-installed-package-and-versioning.md) names the
package's targets and says "and nothing else", and
[ADR-0017](decisions/ADR-0017-serial-framing-placement.md) is why `serial/`
joined one rather than becoming a new one.

Why any of it is in the package at all, given that the point of `Transport`
(ADR-0005) is that anyone can implement it: because none of it is a
**convenience**. `fragment_size()` is arithmetic that took a unit suite to get
right, `SendQueue` is the fix for a defect that killed an upload on real
hardware and that the entire simulated suite was blind to (PN §9 A22), and the
serial framing is a protocol an adapter cannot skip and cannot guess. An
adapter author who cannot get them from the package re-derives all three,
including the bug.

The public surface is in `namespace smply::transport`. `serial/base64.hpp` is
installed because `serial_framing.hpp` includes it, but it is
`smply::transport::detail` and not part of the promise.

### `common/ble_framing.hpp` — one SMP message into GATT writes

```cpp
inline constexpr std::uint16_t kAttHeaderSize = 3;   // ATT opcode + handle
inline constexpr std::uint16_t kMinAttMtu     = 23;  // from the core spec
inline constexpr std::size_t   kMinFragment   = 20;  // what kMinAttMtu leaves
inline constexpr std::size_t   kMaxFragment   = 512;

// max_pdu - 3, clamped to [kMinFragment, kMaxFragment].
[[nodiscard]] constexpr std::size_t fragment_size(std::uint16_t max_pdu) noexcept;

class Fragmenter {
public:
    constexpr Fragmenter(ConstBytes message, std::size_t fragment) noexcept;

    [[nodiscard]] constexpr bool        done() const noexcept;
    [[nodiscard]] constexpr ConstBytes  next() noexcept;   // advances
    [[nodiscard]] constexpr std::size_t remaining() const noexcept;
    [[nodiscard]] constexpr std::size_t count() const noexcept;
};
```

* **The clamp is not decoration.** A stack reporting a PDU below the
  specification minimum — or zero, before the link is up — would otherwise
  yield a fragment size of zero and an adapter that never makes progress.
* **`Fragmenter` borrows the message**, which must outlive it. A zero
  `fragment` is clamped to 1, so a caller bug is slow rather than infinite.
* Read the MTU **per `send()`**: on Windows it is negotiated after connect, so
  a value cached at connect time is the wrong one (`design.md` §10).

### `common/send_queue.hpp` — admission for one background writer

```cpp
enum class Admission : std::uint8_t { StartWriter, Queued, Busy };

struct SendCounters {
    std::uint64_t deferred = 0;   // Queued admissions
    std::uint64_t refused  = 0;   // Busy admissions
};

class SendQueue {
public:
    [[nodiscard]] Admission offer(std::vector<std::byte> message);
    [[nodiscard]] std::optional<std::vector<std::byte>> next_for_writer();
    void discard_queued() noexcept;

    [[nodiscard]] bool writing() const noexcept;
    [[nodiscard]] bool queued()  const noexcept;
    [[nodiscard]] SendCounters counters() const noexcept;
};
```

**Exactly one message may wait while another is being written.** That is the
whole design, and it is what a naive "a write is in progress" flag gets wrong:
the device's answer can reach the client *before* the local write's own
completion has been scheduled, and the flag then refuses the next message on a
perfectly healthy link. On the bench, that killed an upload partway through a
run (PN §9 A22).

* `offer()` answers `StartWriter` (no writer live — **the caller must start
  one**), `Queued` (parked beside a running writer) or `Busy` (one writing and
  one waiting: the medium genuinely is not draining). It takes ownership on the
  first two; on `Busy` the message is dropped, which is correct because the
  caller reports the failure and the layer above owns the retry.
* **`next_for_writer()` returning `nullopt` releases the writer.** A writer must
  call it until it answers `nullopt` and then exit, and must not exit on any
  other condition — a claim left set makes every later `send()` answer `Busy`
  on a healthy link and hangs a `close()` that waits for the writer.
* **Not thread-safe, deliberately.** The adapter owns one mutex and this is one
  of the things it guards.
* `counters()` exists so that a green bench run is distinguishable from a run in
  which the race did not fire (ADR-0015). `deferred == 0` everywhere means the
  latter, not that the queue works.

### `common/link_state.hpp` — the three-phase shutdown

```cpp
enum class LinkPhase : std::uint8_t { Open, Closing, Closed };

class LinkState {
public:
    [[nodiscard]] constexpr LinkPhase phase() const noexcept;
    [[nodiscard]] constexpr bool is_open() const noexcept;
    [[nodiscard]] constexpr bool is_closing_or_closed() const noexcept;
    [[nodiscard]] constexpr bool may_send() const noexcept;
    [[nodiscard]] constexpr bool may_deliver() const noexcept;
    [[nodiscard]] constexpr bool begin_close() noexcept;  // true iff this call started it
    constexpr void finish_close() noexcept;
};
```

* **`may_deliver()` goes false at `begin_close()`, not at `finish_close()`.** An
  adapter usually has callbacks queued or in flight when `close()` is called;
  the transport contract says none of them may arrive, so the answer has to
  change at the start of the close.
* **`begin_close()`'s return is what makes `close()` idempotent**: do the
  revoke-and-teardown work only when it says true.

### `common/smp_ble_uuid.hpp` — the SMP service and characteristic

```cpp
using Uuid128 = std::array<std::uint8_t, 16>;

// Canonical RFC 4122 order -- most significant byte first, the order the
// digits are written in, so a reader can check them against the spec by eye.
inline constexpr Uuid128          kSmpServiceUuid;
inline constexpr Uuid128          kSmpCharacteristicUuid;
inline constexpr std::string_view kSmpServiceUuidString;
inline constexpr std::string_view kSmpCharacteristicUuidString;

// A platform GUID structure is not in canonical order. This is the one place
// that difference is dealt with; the shifts are explicit, so the result does
// not depend on the host's byte order.
struct Uuid128Fields { std::uint32_t data1; std::uint16_t data2, data3;
                       std::array<std::uint8_t, 8> data4; };

[[nodiscard]] constexpr Uuid128Fields uuid_fields(const Uuid128&) noexcept;
```

The bytes and the endian split are unit-tested on every platform, because
getting a 128-bit UUID's byte order wrong produces a scan that finds nothing
and looks exactly like a device that is switched off. Filtering a scan on the
**service UUID** is reliable; matching on **name** requires an *active* scan,
because Zephyr's `smp_svr` puts the name in the scan response (PN §8 S22).

### `serial/` — MCUmgr's console framing, both directions

**Not a transport.** Nothing here opens a port: `termios`, `CreateFile`, the
reader thread and its `Dispatcher` are the application's. What this is, is the
protocol an adapter would otherwise have to re-derive from Zephyr's source —
see [`design.md`](design.md) §12 for the loop an adapter writes around it and
[`protocol-notes.md`](protocol-notes.md) §8 for the wire format.

```cpp
// serial/crc16.hpp
[[nodiscard]] constexpr std::uint16_t crc16_xmodem(std::uint16_t seed, ConstBytes) noexcept;

// serial/serial_framing.hpp
inline constexpr std::array<std::byte, 2> kPacketMarker;    // 0x06 0x09
inline constexpr std::array<std::byte, 2> kFragmentMarker;  // 0x04 0x14
inline constexpr std::size_t kMaxFrame          = 127;  // marker + base64 + '\n'
inline constexpr std::size_t kMarkerSize        = 2;    // not base64-encoded
inline constexpr std::size_t kTerminatorSize    = 1;    // the '\n'
inline constexpr std::size_t kMaxBase64PerFrame = 124;  // characters, NOT bytes
inline constexpr std::size_t kMaxRawPerFrame    = 93;   // bytes
inline constexpr std::size_t kMaxSerialPacket   = 65533; // what the length field holds

// How one frame splits, mirroring mcumgr_serial_tx_pkt(): the CRC is never
// split across frames. Shared by next_frame() and count() so they cannot drift.
struct FramePlan { std::size_t triplets = 0; bool carries_crc = false; };
constexpr FramePlan plan_frame(std::size_t packet_size, std::size_t offset, bool first) noexcept;

class SerialFramer {                       // outbound: one message -> frames
public:
    explicit SerialFramer(ConstBytes packet) noexcept;   // borrows; must outlive
    [[nodiscard]] bool        done() const noexcept;
    [[nodiscard]] std::size_t next_frame(MutBytes out) noexcept;  // 0 if out < kMaxFrame
    [[nodiscard]] std::size_t count() const noexcept;
};

class LineSplitter {                       // inbound: reads -> lines
public:
    explicit LineSplitter(std::size_t max_line = kMaxFrame) noexcept;
    [[nodiscard]] std::optional<ConstBytes> next_line(ConstBytes& chunk) noexcept;
    void reset() noexcept;
    [[nodiscard]] std::size_t dropped_lines() const noexcept;
    [[nodiscard]] std::size_t buffered() const noexcept;
};

struct SerialCounters {    // every field starts at 0
    std::uint64_t ignored = 0, crc_failures = 0, framing_errors = 0, packets = 0;
};

class SerialDeframer {                     // inbound: lines -> SMP packets
public:
    enum class Outcome : std::uint8_t { NeedMore, Packet, Ignored, Error };
    explicit SerialDeframer(std::size_t max_packet = limits::kMaxAssemblyBuffer) noexcept;
    [[nodiscard]] Outcome    feed_line(ConstBytes line) noexcept;
    [[nodiscard]] ConstBytes packet() const noexcept;   // valid until the next call
    void reset() noexcept;
    [[nodiscard]] std::size_t buffered() const noexcept;
    [[nodiscard]] std::size_t capacity() const noexcept;
    [[nodiscard]] std::size_t peak_buffered() const noexcept;
    [[nodiscard]] std::size_t max_packet() const noexcept;
    [[nodiscard]] SerialCounters counters() const noexcept;
};
```

Five things a caller has to know:

* **`124` is base64 characters and `93` is payload bytes.** They are different
  numbers for the same frame, and the transport specification's phrasing
  invites conflating them.
* **`next_frame()` needs a `kMaxFrame` buffer** and answers `0` for a smaller
  one without advancing, so a caller that fixes its buffer loses nothing. An
  empty message yields no frames at all, which mirrors the reference — and so
  does one above `kMaxSerialPacket`, because the two-byte length field cannot
  describe it and truncating it would put a length on the wire that contradicts
  the bytes after it. A *maximal* SMP message is over that ceiling (its own
  `length` is 16-bit, so 8 + 65535 = 65543), which is why the limit is worth
  stating rather than assuming away.
* **`Ignored` keeps the packet in progress; `Error` discards it.** A console
  carrying a shell and a log backend produces `Ignored` constantly and that is
  not a fault — `counters().ignored` will be large on a healthy link.
* **`packet()` is borrowed until the next `feed_line()`**, and an adapter
  marshalling to the client context must copy it.
* **`max_packet` is the bound that matters**, and it is checked against the
  device's declared length before the buffer grows past one frame's worth. The
  default is `limits::kMaxAssemblyBuffer`; an adapter with a tighter budget
  should say so.

`Transport::max_message_size()` is **not** `kMaxRawPerFrame`. A whole SMP
message spans as many frames as it needs, exactly as a BLE message spans GATT
packets; reporting the frame size there would cap every upload chunk at 93
bytes for no reason. It should be at most `kMaxSerialPacket`.

### `serial_port/` — the reference serial port adapter (target `smply::serial_port`, **not installed**)

The pieces of a `Transport` over a UART, a USB CDC ACM port or a
pseudo-terminal, carrying the framing above: its configuration, its counters,
and the byte-level halves that are the same on every platform. The transport
is `SerialPortTransport`, over POSIX `termios` or Win32 overlapped I/O. It is a
reference adapter like `winrt_ble`: built and
tested in-tree, outside the stable surface of ADR-0016 clause 4, and not in
the installed package
([ADR-0020](decisions/ADR-0020-serial-port-reference-adapter.md)). The mechanics
are in [`design.md`](design.md) §13.

```cpp
// serial_port/serial_port_config.hpp
enum class FlowControl : std::uint8_t { None, RtsCts };
inline constexpr std::size_t kDefaultSerialMessageSize = 256;
inline constexpr std::size_t kMinSerialMessageSize     = 128;

struct SerialPortConfig {
    std::string   path;                          // "/dev/ttyACM0", "COM4"
    std::uint32_t baud = 115200;                 // always 8N1
    FlowControl   flow = FlowControl::None;
    std::size_t   max_message_size = kDefaultSerialMessageSize;
};
[[nodiscard]] bool         is_supported_baud(std::uint32_t) noexcept;
[[nodiscard]] Result<void> validate(const SerialPortConfig&);   // InvalidArgument

struct SerialLinkCounters {
    SerialCounters deframe;          // ignored, crc_failures, framing_errors, packets
    std::uint64_t  dropped_lines = 0;
    SendCounters   send;             // deferred, refused
    std::uint64_t  bytes_read = 0, bytes_written = 0;
};

// serial_port/serial_link.hpp -- the byte-level halves, no port involved
[[nodiscard]] std::vector<std::byte> frame_message(ConstBytes message);
class SerialInbound {
public:
    explicit SerialInbound(std::size_t max_packet = limits::kMaxAssemblyBuffer) noexcept;
    template <typename OnPacket> void feed(ConstBytes chunk, OnPacket&& on_packet);
    void reset() noexcept;
    [[nodiscard]] SerialCounters deframe_counters() const noexcept;
    [[nodiscard]] std::uint64_t  dropped_lines() const noexcept;
};

// serial_port/serial_port_transport.hpp
class SerialPortTransport final : public Transport {
public:
    [[nodiscard]] static Result<std::unique_ptr<SerialPortTransport>>
    open(const SerialPortConfig&, Dispatcher& inbound);
    ~SerialPortTransport() override;                  // calls close()

    [[nodiscard]] Result<void> send(ConstBytes) override;
    [[nodiscard]] std::size_t  max_message_size() const noexcept override;
    [[nodiscard]] std::size_t  message_overhead() const noexcept override;  // 4
    void set_listener(TransportListener*) noexcept override;
    void close() noexcept override;

    [[nodiscard]] SerialLinkCounters counters() const;  // any thread
};
```

What a caller has to know:

* **`max_message_size` is a whole SMP message, and 256 is a cautious
  default.** Over serial a device accepts at most `buf_size − 4`
  (protocol-notes §9, A25); `message_overhead()` returns those four bytes, and
  the core takes them off `buf_size` (ADR-0024), so a larger cap is safe
  against a device that reports its `buf_size`.
* **`SerialInbound`'s counters are cumulative** and survive `reset()`: they
  describe the link, not the packet in progress.
* **`open()` is also how to reconnect.** It answers `Disconnected` for a port
  that does not exist (yet), which is what a USB port looks like mid-reset, so
  a reconnect loop retries exactly that. It answers `InvalidArgument` for a
  path that is not a serial port and `TransportError` for one another process
  holds, and retrying helps with neither.
* **Every failure ends the link** with one `on_disconnected()`. There is no
  `on_transport_error()` from this adapter.
* **After a reset**, a USB CDC port reports a disconnect and a hardware UART
  reports nothing. Set `UpdatePlan::disconnect_grace` to a few seconds for a
  UART, and reopen by path on `ReconnectRequired` in both cases
  ([`design.md`](design.md) §13).
* **One I/O thread per open port**, owned by the transport. Inbound bytes reach
  the listener only through the `Dispatcher`, which must be drained.
  `close()` joins the thread and never touches the `Dispatcher`.

---

## Representative usage

**All of this is runnable.** The loop sketched below is written once, as code,
in `smply::UpdateRun` (`smply/run/update_run.hpp`, target `smply::run`,
installed). `examples/cli_dfu/main.cpp`,
`examples/serial_dfu/main.cpp` and `examples/winrt_ble_dfu/main.cpp` drive their
updates through it, against a stub device on another thread, a serial port and a
radio; `cli_dfu` runs on every push as the `cli_dfu_demo` test. What they send
comes from `smply::dfu_app::UpdateInputs` (`support/dfu_app/update_inputs.hpp`):
one file, a build per slot or a package, always handed to the image-list
`start()`. Where the sketches and the code differ, the code is the one that
compiles.

### Portable: one update, through the update run

An application builds the client, the groups and the updater, supplies three
hooks, and hands the run its image list and plan. The run owns the rest:
starting the update with its own event handler, noting events and acting on
them after the poll that raised them, the reconnect episode around
`ReconnectPolicy`, the confirm, and the wait on the earliest deadline. Should
the updater refuse the run's `confirm()` or `resume_after_reconnect()`, which
only a bug can cause, the run cancels the update and reports
`ErrorCode::Internal` naming the call, rather than leave it waiting.

```cpp
smply::DispatcherWait wait;          // the real wait: steady clock,
smply::Dispatcher inbound{wait.waker()};      // woken by the dispatcher,
wait.deliver_from(inbound);                   // which it drains after each wake

MyTransport      transport{inbound /* ... */};
smply::SmpClient client{transport};
smply::ImageManagement img{client};
smply::OsManagement    os{client};
smply::FirmwareUpdater updater{client, img, os};

smply::UpdateRun run{client, updater, wait,
    smply::UpdateRunSettings{
        // No defaults: ReconnectSettings{} means "do not reconnect". The
        // ceiling on waiting for a device that never returns is
        // max_attempts x max_delay, here about 40 s (ADR-0027).
        .reconnect = {.first_delay = std::chrono::milliseconds{500},
                      .max_delay = std::chrono::seconds{8},
                      .max_attempts = 6},
        .overall_timeout = std::chrono::minutes{10}},
    smply::UpdateRunHooks{
        // Once per attempt, after the policy's delay, never inside a callback.
        .open_link = [&](const smply::ReconnectAttempt&) {
            auto* link = app.reconnect();     // owned by the application
            return link ? smply::LinkAttempt::opened(*link)
                        : smply::LinkAttempt::retry();
        },
        // The device runs the new image, unconfirmed: the only chance to
        // decide it works. Stop leaves it to revert on the next reset.
        .approve = [&] { return app.self_test_passes() ? smply::Approval::Confirm
                                                       : smply::Approval::Stop; },
        .observe = [&](const smply::UpdateEvent& ev) { ui.show(ev); },
    }};

// Starts the update and blocks until it ends. Or run(targets, plan) for an
// image list.
const smply::UpdateRunOutcome outcome = run.run(source, plan);
// outcome.end: Finished (outcome.result is the updater's own), Refused (start()
// refused it, and nothing was sent), StoppedBeforeConfirm, or TimedOut;
// outcome.gave_up_reconnecting says whether the updater was told. After a stop
// or a timeout, run() with no arguments carries the same update on.
```

`open_link` may also answer `LinkAttempt::retry(error)` (not yet, and why: the
updater is told the last reason if the policy runs out) or
`LinkAttempt::give_up(error)` (stop now). `serial_dfu` retries a port that is
absent and gives up on one that exists and refuses.

### Underneath: the loop the run writes

What `UpdateRun` does, written out, for an application that cannot use it (a
GUI event loop that must not block, say):

```cpp
MyTransport      transport{/* ... */};
smply::SmpClient client{transport};
smply::ImageManagement img{client};
smply::OsManagement    os{client};
smply::FirmwareUpdater updater{client, img, os};

smply::MemoryImageSource source{firmware_bytes};
smply::UpdatePlan plan;                       // TestThenConfirm by default,
                                              // so ConfirmationRequired will arrive

// The handler runs inside poll(). It records what was asked; the loop acts on
// it, because reconnecting and self-testing are the application's own work.
struct { bool reconnect = false, confirm = false, done = false; } pending;
const auto on_event = smply::overloaded{
    [&](const smply::UploadProgress& p) { ui.set_progress(p.transferred, p.total); },
    [&](const smply::UpdateStateChanged& e) { ui.set_status(smply::to_string(e.to)); },
    [&](const smply::DisconnectExpected&) { ui.set_status("device rebooting"); },
    [&](const smply::ReconnectRequired&) { pending.reconnect = true; },
    [&](const smply::ConfirmationRequired&) { pending.confirm = true; },
    [&](const smply::UpdateFinished& e) {
        pending.done = true;
        if (e.result) ui.done();
        else          ui.error(smply::to_string(e.result.error()));
    },
};
if (const auto begun = updater.start(source, plan,
        [&](const smply::UpdateEvent& ev) { std::visit(on_event, ev); }); !begun) {
    return ui.error(smply::to_string(begun.error()));
}

while (!pending.done) {                        // the pump: one thread, no magic
    dispatcher.drain();                        // inbound bytes -> client
    client.poll(std::chrono::steady_clock::now());   // the updater's timers too

    if (std::exchange(pending.reconnect, false)) {
        if (auto* link = app.reconnect()) {    // a real reconnect retries with backoff
            client.rebind_transport(*link);
            static_cast<void>(updater.resume_after_reconnect());
        } else {
            updater.reconnect_failed(smply::Error{smply::ErrorCode::Disconnected, "gave up"});
        }
    }
    if (std::exchange(pending.confirm, false)) {
        // The device is running the new image, unconfirmed. This is the only
        // chance to decide it works; doing nothing leaves it to revert.
        if (app.self_test_passes()) static_cast<void>(updater.confirm());
        else                        updater.cancel();
    }

    // Sleep until the next deadline, woken early by Dispatcher's wake
    // callback. The client's includes the updater's reconnect grace timer.
    app.wait_until(client.next_deadline());
}
```

### Low-level: a single request

```cpp
img.get_state([](smply::Result<smply::ImageState> r) {
    if (!r) { log(smply::to_string(r.error())); return; }
    for (const auto& s : r->slots)
        log("image {} slot {} v{} active={} confirmed={}",
            s.image, s.slot, s.version, s.active, s.confirmed);
});
```

### Cancelling an upload

```cpp
const auto handle = img.upload(source, {}, on_progress, on_done);
// later, from the same thread:
img.cancel(handle);       // on_done fires once with ErrorCode::Cancelled
```

`UploadHandle` carries only a generation, so the operations live on
`ImageManagement` — a handle holding a pointer to its group would dangle once
the group went away, instead of going quietly inert (ADR-0008).
