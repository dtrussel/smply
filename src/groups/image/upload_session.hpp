// SPDX-License-Identifier: Apache-2.0
#ifndef SMPLY_SRC_GROUPS_IMAGE_UPLOAD_SESSION_HPP
#define SMPLY_SRC_GROUPS_IMAGE_UPLOAD_SESSION_HPP

/// \file
/// The upload decision logic, as pure functions
/// ([ADR-0008](docs/decisions/ADR-0008-upload-state-ownership.md)).
///
/// No client, no transport, no clock, no `ImageSource`: these functions say
/// *what* should happen next and the driver does it. That is what makes every
/// row of the response table in docs/design.md section 6 a table-driven unit
/// test rather than a scenario needing a fake device.
///
/// **The rule the whole file exists to enforce: the server's `off` is
/// authoritative.** It may come back larger than what was sent, smaller, or
/// zero, and every one of those is legal (docs/protocol-notes.md section 6,
/// rule 5). Nothing here computes `next_off = off + sent`; a client that does
/// silently corrupts the flashed image instead of failing.

#include "smply/bytes.hpp"
#include "smply/clock.hpp"
#include "smply/error.hpp"
#include "smply/limits.hpp"
#include "smply/result.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace smply::upload {

/// Everything about one upload that does not change while it runs.
struct UploadConfig
{
    /// Total bytes to transfer. Never zero: an empty file is rejected before a
    /// session exists.
    std::uint64_t image_size = 0;
    /// Negotiated payload per chunk, at least `limits::kUploadChunkMin`.
    std::uint32_t chunk_size = 0;
    /// The image number, sent in every first packet.
    std::uint32_t image = 0;
    /// SHA-256 of the whole file. Absent disables the device's resume and
    /// `match` checks (docs/protocol-notes.md section 6, rule 1).
    std::optional<Hash> sha;
    /// Ask the server to reject a version that is not newer (A11).
    bool upgrade_only = false;

    std::uint32_t max_chunk_retries = limits::kMaxChunkRetries;
    std::uint32_t max_restarts = limits::kMaxUploadRestarts;
    std::uint32_t max_no_progress = limits::kMaxNoProgress;

    /// The deadline of a first packet, which may trigger an implicit erase of
    /// unbounded duration (A7).
    Duration first_chunk_timeout = limits::kFirstChunkTimeout;
    /// The deadline of the last chunk, answered only after a device with the
    /// image check has hashed the whole image out of flash (A19).
    Duration final_chunk_timeout = limits::kFinalChunkTimeout;
    /// The deadline of every other chunk.
    Duration chunk_timeout = limits::kDefaultTimeout;
};

/// Where an upload has got to.
enum class Phase : std::uint8_t
{
    Idle,      ///< Nothing sent yet, or a resume is about to ask again.
    Sending,   ///< A request is out, or the next one is ready.
    Done,      ///< The device holds the whole image.
    Failed,    ///< Terminal.
    Suspended, ///< The link dropped. The session is still good; `resume()` continues it.
};

/// The mutable half. Everything a resume needs is in here.
struct UploadState
{
    /// The offset the **server** has acknowledged. The only source of progress,
    /// so progress can never overstate what the device stored.
    std::uint64_t confirmed_off = 0;
    /// What the outstanding request asked for, kept so a timeout can retransmit
    /// byte-identical bytes.
    std::uint64_t in_flight_off = 0;
    std::uint32_t in_flight_len = 0;
    bool in_flight_first_packet = false;

    std::uint32_t consecutive_no_progress = 0;
    std::uint32_t restarts = 0;
    std::uint32_t retries = 0;

    /// The server has acknowledged at least one byte of this session. Once set
    /// it stays set across restarts and resumes, and it is what stops a
    /// completion on a *re-sent* first packet (rule 9b, then 9a) from being
    /// reported as "the device already held this image".
    bool progressed = false;

    /// The next request must carry `len`, `sha`, `image` and `upgrade` -- set
    /// after a restart and before a resume (docs/protocol-notes.md section 6,
    /// rule 7).
    bool first_packet_pending = true;
    Phase phase = Phase::Idle;

    /// The offset last handed out as progress (`Step::progress`), so the same
    /// offset is never reported twice.
    std::uint64_t reported_off = 0;
};

/// What to put on the wire. The bytes themselves are the driver's business.
struct UploadRequest
{
    std::uint64_t off = 0;
    std::uint32_t length = 0;
    /// Include `len`, `sha`, `image` and `upgrade`. Always paired with
    /// `off == 0`: the server only runs its resume and already-present checks
    /// on a request at offset zero.
    bool first_packet = false;

    [[nodiscard]] friend constexpr bool operator==(const UploadRequest&,
                                                   const UploadRequest&) noexcept = default;
};

/// What came back, already decoded and stripped of transport detail.
struct UploadResponse
{
    /// The server's offset. Absent on a success is malformed.
    std::optional<std::uint64_t> off;
    /// Only on the final chunk, and only where the device was built with the
    /// image check (A6). Absent is not an error; `false` is.
    std::optional<bool> match;
    /// Set instead of the above when there was no usable response: a timeout, a
    /// device error, a disconnect.
    std::optional<Error> failure;
};

/// What the driver should do next.
enum class Action : std::uint8_t
{
    SendChunk, ///< Send `Step::request`.
    Complete,  ///< The upload succeeded; `Step::match` carries the device's verdict.
    Fail,      ///< Terminal; `Step::error` says why.
    /// The link dropped: this attempt is over, as for `Fail`, but the session
    /// is kept and `resume()` continues it. `Step::error` says why.
    Suspend,
};

/// One decision.
///
/// A restart is deliberately **not** its own action. It is "set
/// `first_packet_pending`, zero `confirmed_off`, then send" -- expressing it as
/// a separate action would let a driver handle it and forget to send anything,
/// which is a hang rather than an error. ADR-0008's sketch listed `Restart`;
/// the behaviour here is the same.
struct Step
{
    Action action = Action::Fail;
    /// `SendChunk` only: what to send. Already recorded in the state, so a
    /// retransmission repeats it byte for byte.
    UploadRequest request;
    Error error;
    std::optional<bool> match;
    /// `Complete` only: the device reported the image complete while answering
    /// a first packet, which is the server's own already-present check firing
    /// (rule 9a). Surfaced as `UploadResult::already_present`.
    bool completed_on_first_packet = false;
    /// `SendChunk` only: the request's deadline, one of `UploadConfig`'s three.
    Duration timeout{};
    /// The confirmed offset to report as progress before acting on this step,
    /// set on `SendChunk` and `Complete` only when it changed since the last
    /// one reported. Read from `confirmed_off`, never from what was sent, so
    /// progress can never overstate what the device stored.
    std::optional<std::uint64_t> progress = std::nullopt;
};

/// Inputs to the exact first-packet CBOR overhead.
struct FirstPacketFields
{
    std::uint64_t image_size = 0;
    std::uint32_t image = 0;
    std::optional<Hash> sha;
    bool upgrade_only = false;
};

/// The three limits that bound a chunk, kept apart on purpose
/// (docs/protocol-notes.md section 8).
struct ChunkBudget
{
    /// The device's whole-SMP-message buffer, from the OS group's mcumgr
    /// parameters. Absent means it was never asked, or the device does not
    /// implement the command (A8), and the conservative default applies.
    std::optional<std::uint32_t> server_buf_size;
    /// `Transport::max_message_size()`. Zero means "no opinion".
    std::size_t transport_max_message_size = 0;
    /// `Transport::message_overhead()`: what the device's buffer spends per
    /// message beyond the SMP message (ADR-0024). Taken off the device's
    /// buffer -- or the default standing in for it -- and nothing else.
    std::size_t transport_message_overhead = 0;
    /// smply's own cap.
    std::uint32_t configured_max = limits::kUploadChunkMax;
};

/// Bytes a first packet costs before any `data`.
///
/// Computed by encoding a probe map with the real values and a zero-length
/// `data` byte string, then adding the byte-string header for a full chunk --
/// never estimated. The first packet is the largest, and using its overhead for
/// every chunk wastes a handful of bytes on the others and guarantees the first
/// one fits (docs/design.md section 6).
[[nodiscard]] std::size_t first_packet_overhead(const FirstPacketFields& fields);

/// Resolves the chunk size, or explains why no workable one exists.
///
/// Fails with `ErrorCode::MessageTooLarge` when the budget cannot fit
/// `limits::kUploadChunkMin` (32) bytes of payload -- the server rejects a
/// first chunk that does not carry the whole MCUboot header
/// (docs/protocol-notes.md section 6, rule 2), so a smaller chunk could never
/// succeed and looping would be worse than failing.
[[nodiscard]] Result<std::uint32_t> compute_chunk_size(const ChunkBudget& budget,
                                                       const FirstPacketFields& fields);

/// The first request of an upload, or the next one. Refuses a session that has
/// failed or is suspended.
///
/// Every function below that returns `SendChunk` has already recorded the
/// request in \p state, and chosen its deadline: the caller sends
/// `Step::request` with `Step::timeout` and decides nothing.
[[nodiscard]] Step plan_next(UploadState& state, const UploadConfig& config);

/// Continues a suspended session: the first request of the resumed attempt.
///
/// Whatever the device holds, the way to find out is to ask, so the request is
/// a first packet carrying the same sha, whose answer is adopted
/// (docs/protocol-notes.md section 6, rule 6). The per-attempt budgets,
/// `retries` and `consecutive_no_progress`, start again; `restarts` is one
/// budget for the whole upload, and `progressed` still rules out
/// already-present (A19). The session does not bound resumes: whoever reopens
/// the link does.
///
/// \return `Fail` with `InvalidState`, and the state untouched, unless the
///         session is `Suspended`.
[[nodiscard]] Step resume(UploadState& state, const UploadConfig& config);

/// Folds one response into the state and says what to do next. A
/// `Disconnected` failure suspends the session; any other that is not retried
/// fails it.
[[nodiscard]] Step on_response(UploadState& state, const UploadResponse& response,
                               const UploadConfig& config);

} // namespace smply::upload

#endif // SMPLY_SRC_GROUPS_IMAGE_UPLOAD_SESSION_HPP
