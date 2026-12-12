// SPDX-License-Identifier: Apache-2.0
//
// The response table from docs/design.md section 6, row by row. No client, no
// transport, no clock -- which is the entire point of ADR-0008: every rule in
// the protocol's most intricate operation is a value-in, value-out assertion.
//
// The rule the suite exists to protect: the server's `off` is authoritative.
// It may come back larger than what was sent, smaller, or zero, and nothing
// here may compute an offset arithmetically.

#include "groups/image/upload_session.hpp"

#include "smply/limits.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_tostring.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

using smply::ConstBytes;
using smply::Error;
using smply::ErrorCode;
using smply::Group;
using smply::Hash;
using smply::MgmtError;
using smply::SmpError;
using smply::upload::Action;
using smply::upload::ChunkBudget;
using smply::upload::compute_chunk_size;
using smply::upload::first_packet_overhead;
using smply::upload::FirstPacketFields;
using smply::upload::on_response;
using smply::upload::Phase;
using smply::upload::plan_next;
using smply::upload::resume;
using smply::upload::Step;
using smply::upload::UploadConfig;
using smply::upload::UploadResponse;
using smply::upload::UploadState;

namespace Catch {
template<>
struct StringMaker<smply::ErrorCode>
{
    static std::string convert(smply::ErrorCode code)
    {
        return std::string{smply::to_string(code)};
    }
};
} // namespace Catch

namespace {

constexpr std::uint64_t kImageSize = 1000;
constexpr std::uint32_t kChunk = 100;

/// A config with round numbers, so an offset in a failure message is readable.
UploadConfig config()
{
    UploadConfig out;
    out.image_size = kImageSize;
    out.chunk_size = kChunk;
    out.sha = Hash{};
    return out;
}

/// State as it is just after a first packet was sent and acknowledged at
/// \p confirmed -- the ordinary mid-upload situation.
UploadState mid_upload(std::uint64_t confirmed)
{
    UploadState state;
    state.confirmed_off = confirmed;
    state.first_packet_pending = false;
    state.phase = Phase::Sending;
    state.in_flight_off = confirmed;
    state.in_flight_len = kChunk;
    state.in_flight_first_packet = false;
    state.progressed = confirmed > 0;
    // Progress up to here has already been reported.
    state.reported_off = confirmed;
    return state;
}

UploadResponse offset(std::uint64_t value)
{
    UploadResponse out;
    out.off = value;
    return out;
}

UploadResponse failure(Error error)
{
    UploadResponse out;
    out.failure = std::move(error);
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// plan_next
// ---------------------------------------------------------------------------

TEST_CASE("the first request is a full first packet at offset zero", "[upload][session]")
{
    // A first packet only does its job at offset zero: that is where the server
    // runs its resume and already-present checks.
    UploadState state;
    const Step step = plan_next(state, config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(step.request.off == 0);
    REQUIRE(step.request.length == kChunk);
    REQUIRE(step.request.first_packet);
}

TEST_CASE("a mid-upload request carries only off and data", "[upload][session]")
{
    UploadState state = mid_upload(300);
    const Step step = plan_next(state, config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(step.request.off == 300);
    REQUIRE(step.request.length == kChunk);
    REQUIRE_FALSE(step.request.first_packet);
}

TEST_CASE("the final chunk is clipped to what is left", "[upload][session]")
{
    UploadConfig cfg = config();
    cfg.image_size = 250;

    UploadState state = mid_upload(200);
    const Step step = plan_next(state, cfg);

    REQUIRE(step.request.length == 50);
}

TEST_CASE("an image smaller than one chunk is a single request", "[upload][session]")
{
    UploadConfig cfg = config();
    cfg.image_size = 40;

    UploadState state;
    const Step step = plan_next(state, cfg);

    REQUIRE(step.request.off == 0);
    REQUIRE(step.request.length == 40);
    REQUIRE(step.request.first_packet);
}

TEST_CASE("a session already at the image size is complete", "[upload][session]")
{
    // Reachable after a resume whose first packet adopted an offset covering
    // the whole image.
    UploadState state = mid_upload(kImageSize);

    const Step step = plan_next(state, config());

    REQUIRE(step.action == Action::Complete);
}

TEST_CASE("a failed session refuses to plan more work", "[upload][session]")
{
    UploadState state = mid_upload(300);
    state.phase = Phase::Failed;

    const Step step = plan_next(state, config());

    REQUIRE(step.action == Action::Fail);
    REQUIRE(step.error.code() == ErrorCode::InvalidState);
}

TEST_CASE("a request the session returns is already recorded", "[upload][session]")
{
    // So a retransmission repeats it byte for byte, and no caller has to
    // remember to record it before sending.
    UploadState state = mid_upload(700);
    state.phase = Phase::Idle;

    const Step step = plan_next(state, config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(state.in_flight_off == 700);
    REQUIRE(state.in_flight_len == kChunk);
    REQUIRE_FALSE(state.in_flight_first_packet);
    REQUIRE(state.phase == Phase::Sending);
}

// ---------------------------------------------------------------------------
// Deadlines
// ---------------------------------------------------------------------------

namespace {

/// A config whose three deadlines are all different, so a test can tell which
/// one a request was given.
UploadConfig timed_config()
{
    UploadConfig out = config();
    out.first_chunk_timeout = std::chrono::seconds{31};
    out.final_chunk_timeout = std::chrono::seconds{32};
    out.chunk_timeout = std::chrono::seconds{3};
    return out;
}

} // namespace

TEST_CASE("each request gets the deadline of its kind", "[upload][session][timeout]")
{
    // A7: a first packet may trigger an implicit erase. A19: the last chunk is
    // answered only after the device hashed the image. Everything else gets the
    // ordinary deadline.
    const UploadConfig cfg = timed_config();
    UploadState state;

    Step step = plan_next(state, cfg);
    REQUIRE(step.request.first_packet);
    CHECK(step.timeout == cfg.first_chunk_timeout);

    step = on_response(state, offset(kChunk), cfg);
    REQUIRE(step.request.off == kChunk);
    CHECK(step.timeout == cfg.chunk_timeout);

    step = on_response(state, offset(kImageSize - kChunk), cfg);
    REQUIRE(step.request.off + step.request.length == kImageSize);
    CHECK(step.timeout == cfg.final_chunk_timeout);
}

TEST_CASE("a first packet that is also the last chunk takes the first-chunk deadline",
          "[upload][session][timeout]")
{
    // A tiny image: the erase is the larger unknown of the two.
    UploadConfig cfg = timed_config();
    cfg.image_size = 40;
    UploadState state;

    const Step step = plan_next(state, cfg);

    REQUIRE(step.request.first_packet);
    REQUIRE(step.request.length == 40);
    CHECK(step.timeout == cfg.first_chunk_timeout);
}

TEST_CASE("a retransmission keeps its request's deadline", "[upload][session][timeout]")
{
    const UploadConfig cfg = timed_config();
    UploadState state;
    static_cast<void>(plan_next(state, cfg));

    const Step retry = on_response(state, failure(Error{ErrorCode::Timeout, "test"}), cfg);

    REQUIRE(retry.action == Action::SendChunk);
    REQUIRE(retry.request.first_packet);
    CHECK(retry.timeout == cfg.first_chunk_timeout);
}

TEST_CASE("a resumed session's first packet takes the first-chunk deadline",
          "[upload][session][timeout]")
{
    const UploadConfig cfg = timed_config();
    UploadState state = mid_upload(500);
    state.phase = Phase::Suspended;

    const Step step = resume(state, cfg);

    REQUIRE(step.request.first_packet);
    CHECK(step.timeout == cfg.first_chunk_timeout);
}

// ---------------------------------------------------------------------------
// Progress
// ---------------------------------------------------------------------------

TEST_CASE("progress is reported only on a confirmed advance", "[upload][session][progress]")
{
    UploadState state;

    const Step first = plan_next(state, config());
    CHECK_FALSE(first.progress.has_value());

    const Step advanced = on_response(state, offset(kChunk), config());
    REQUIRE(advanced.progress.has_value());
    CHECK(*advanced.progress == kChunk);

    // A retransmission moved nothing.
    const Step retry = on_response(state, failure(Error{ErrorCode::Timeout, "test"}), config());
    REQUIRE(retry.action == Action::SendChunk);
    CHECK_FALSE(retry.progress.has_value());
}

TEST_CASE("a repeated offset reports no progress", "[upload][session][progress]")
{
    UploadState state = mid_upload(300);

    const Step step = on_response(state, offset(300), config());

    REQUIRE(step.action == Action::SendChunk);
    CHECK_FALSE(step.progress.has_value());
}

TEST_CASE("progress follows the server back to zero on a restart", "[upload][session][progress]")
{
    // What the device holds went back to nothing, and the report says so.
    UploadState state = mid_upload(300);

    const Step step = on_response(state, offset(0), config());

    REQUIRE(step.request.first_packet);
    REQUIRE(step.progress.has_value());
    CHECK(*step.progress == 0);
}

TEST_CASE("completion reports the last advance", "[upload][session][progress]")
{
    UploadState state = mid_upload(kImageSize - kChunk);

    const Step step = on_response(state, offset(kImageSize), config());

    REQUIRE(step.action == Action::Complete);
    REQUIRE(step.progress.has_value());
    CHECK(*step.progress == kImageSize);
}

TEST_CASE("a failure reports no progress", "[upload][session][progress]")
{
    UploadState state = mid_upload(300);

    const Step step = on_response(state, offset(kImageSize + 1), config());

    REQUIRE(step.action == Action::Fail);
    CHECK_FALSE(step.progress.has_value());
}

// ---------------------------------------------------------------------------
// The response table
// ---------------------------------------------------------------------------

TEST_CASE("ordinary progress advances to the server's offset", "[upload][session]")
{
    UploadState state = mid_upload(300);

    const Step step = on_response(state, offset(400), config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(state.confirmed_off == 400);
    REQUIRE(step.request.off == 400);
    REQUIRE(state.consecutive_no_progress == 0);
}

TEST_CASE("an offset larger than what was sent is accepted", "[upload][session]")
{
    // Legal and not an error: the server is the authority on how much it has,
    // and a client that insisted on its own arithmetic would desynchronise.
    UploadState state = mid_upload(300);

    const Step step = on_response(state, offset(650), config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(state.confirmed_off == 650);
    REQUIRE(step.request.off == 650);
}

TEST_CASE("a rewind is followed, not argued with", "[upload][session]")
{
    UploadState state = mid_upload(500);

    const Step step = on_response(state, offset(200), config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(state.confirmed_off == 200);
    REQUIRE(step.request.off == 200);
    REQUIRE(state.consecutive_no_progress == 1);
}

TEST_CASE("a server that stops advancing fails after the budget", "[upload][session]")
{
    // Following a rewind forever is a hang; the budget turns it into an error.
    UploadState state = mid_upload(300);
    const UploadConfig cfg = config();

    for (std::uint32_t i = 0; i < cfg.max_no_progress; ++i) {
        const Step step = on_response(state, offset(300), cfg);
        INFO("repetition " << i);
        REQUIRE(step.action == Action::SendChunk);
    }

    const Step step = on_response(state, offset(300), cfg);
    REQUIRE(step.action == Action::Fail);
    REQUIRE(step.error.code() == ErrorCode::UpdateFailed);
    REQUIRE(state.phase == Phase::Failed);
}

TEST_CASE("progress resets the no-progress budget", "[upload][session]")
{
    UploadState state = mid_upload(300);

    static_cast<void>(on_response(state, offset(300), config()));
    REQUIRE(state.consecutive_no_progress == 1);

    static_cast<void>(on_response(state, offset(400), config()));
    REQUIRE(state.consecutive_no_progress == 0);
}

TEST_CASE("offset zero mid-upload restarts with a full first packet", "[upload][session]")
{
    // Rule 7: the client must re-send every field the original first packet
    // carried, or the server cannot rebuild the session.
    UploadState state = mid_upload(600);

    const Step step = on_response(state, offset(0), config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(step.request.off == 0);
    REQUIRE(step.request.first_packet);
    REQUIRE(state.confirmed_off == 0);
    REQUIRE(state.restarts == 1);
}

TEST_CASE("restarts are bounded", "[upload][session]")
{
    UploadState state = mid_upload(600);
    const UploadConfig cfg = config();

    for (std::uint32_t i = 0; i < cfg.max_restarts; ++i) {
        state.in_flight_first_packet = false;
        const Step step = on_response(state, offset(0), cfg);
        INFO("restart " << i);
        REQUIRE(step.action == Action::SendChunk);
    }

    state.in_flight_first_packet = false;
    const Step step = on_response(state, offset(0), cfg);
    REQUIRE(step.action == Action::Fail);
    REQUIRE(step.error.code() == ErrorCode::UpdateFailed);
}

TEST_CASE("the offset the whole image is byte-complete", "[upload][session]")
{
    UploadState state = mid_upload(900);

    const Step step = on_response(state, offset(kImageSize), config());

    REQUIRE(step.action == Action::Complete);
    REQUIRE(state.confirmed_off == kImageSize);
    REQUIRE(state.phase == Phase::Done);
}

TEST_CASE("a device that already holds the image completes the first packet", "[upload][session]")
{
    // Given a full sha, the server checks the target slot before writing
    // anything: if the image is already there it answers with the size and a
    // match. The upload finishes having transferred nothing.
    UploadState state;
    const Step first = plan_next(state, config());

    UploadResponse response = offset(kImageSize);
    response.match = true;
    const Step step = on_response(state, response, config());

    REQUIRE(step.action == Action::Complete);
    REQUIRE(step.match == true);
    REQUIRE(state.confirmed_off == kImageSize);

    // And it says *which kind* of completion this was. `off` alone cannot
    // distinguish it from a transfer that finished -- both report the whole
    // image -- so the fact is recorded here, where the answer is still known.
    REQUIRE(step.completed_on_first_packet);
}

TEST_CASE("a transfer that finishes normally is not reported as already present",
          "[upload][session]")
{
    // The other side of the flag: the last chunk of a real transfer completes
    // with the same `off == image_size`, and must not look like the device
    // already had the image.
    UploadState state = mid_upload(kImageSize - 40);
    const Step chunk = plan_next(state, config());
    REQUIRE_FALSE(chunk.request.first_packet);

    UploadResponse response = offset(kImageSize);
    response.match = true;
    const Step step = on_response(state, response, config());

    REQUIRE(step.action == Action::Complete);
    CHECK_FALSE(step.completed_on_first_packet);
}

TEST_CASE("a retransmitted final chunk is not reported as already present", "[upload][session]")
{
    // Rules 9b then 9a, as every update on the bench played them out before
    // the final chunk had its own deadline: the response to the last chunk is
    // late, the retransmission is answered `off == 0` because the server has
    // already completed and reset its session, the client re-sends a first
    // packet, and the server completes *that* by its already-present check.
    // The image it finds is the one this session just sent. Reporting that as
    // "already held" made a 134 KiB transfer read as a skip.
    UploadState state = mid_upload(kImageSize - 40);
    const Step last = plan_next(state, config());
    REQUIRE_FALSE(last.request.first_packet);

    const Step restart = on_response(state, offset(0), config());
    REQUIRE(restart.action == Action::SendChunk);
    REQUIRE(restart.request.first_packet);

    UploadResponse done = offset(kImageSize);
    done.match = true;
    const Step step = on_response(state, done, config());

    REQUIRE(step.action == Action::Complete);
    REQUIRE(step.match == true);
    CHECK_FALSE(step.completed_on_first_packet);
}

TEST_CASE("a first packet that completes with no prior progress is already present",
          "[upload][session]")
{
    // The flag's positive case again, but through a restart: the very first
    // response is `off == 0` (the server forgot a session, rule 7), the second
    // first packet completes. Nothing was ever acknowledged, so the device did
    // hold the image beforehand.
    UploadState state;
    static_cast<void>(plan_next(state, config()));
    const Step restart = on_response(state, offset(0), config());
    REQUIRE(restart.request.first_packet);

    UploadResponse done = offset(kImageSize);
    done.match = true;
    const Step step = on_response(state, done, config());

    REQUIRE(step.action == Action::Complete);
    CHECK(step.completed_on_first_packet);
}

TEST_CASE("an offset beyond the image is malformed", "[upload][session][hostile]")
{
    UploadState state = mid_upload(900);

    const Step step = on_response(state, offset(kImageSize + 1), config());

    REQUIRE(step.action == Action::Fail);
    REQUIRE(step.error.code() == ErrorCode::MalformedMessage);
}

TEST_CASE("a success with no offset is malformed", "[upload][session][hostile]")
{
    // Rule 10: a successful upload response always carries `off`.
    UploadState state = mid_upload(300);

    const Step step = on_response(state, UploadResponse{}, config());

    REQUIRE(step.action == Action::Fail);
    REQUIRE(step.error.code() == ErrorCode::MalformedMessage);
}

// ---------------------------------------------------------------------------
// match
// ---------------------------------------------------------------------------

TEST_CASE("match false fails the upload", "[upload][session]")
{
    // The device hashed what it flashed and it is not the file. Nothing else
    // detects that.
    UploadState state = mid_upload(900);
    UploadResponse response = offset(kImageSize);
    response.match = false;

    const Step step = on_response(state, response, config());

    REQUIRE(step.action == Action::Fail);
    REQUIRE(step.error.code() == ErrorCode::ImageMismatch);
}

TEST_CASE("an absent match is not an error", "[upload][session]")
{
    // A6: whether `match` appears at all depends on a Kconfig option, so its
    // absence says nothing about the upload.
    UploadState state = mid_upload(900);

    const Step step = on_response(state, offset(kImageSize), config());

    REQUIRE(step.action == Action::Complete);
    REQUIRE_FALSE(step.match.has_value());
}

TEST_CASE("match true is carried to the result", "[upload][session]")
{
    UploadState state = mid_upload(900);
    UploadResponse response = offset(kImageSize);
    response.match = true;

    const Step step = on_response(state, response, config());

    REQUIRE(step.action == Action::Complete);
    REQUIRE(step.match == true);
}

// ---------------------------------------------------------------------------
// Failures that are not responses
// ---------------------------------------------------------------------------

TEST_CASE("a timeout retransmits the identical request", "[upload][session]")
{
    // Safe by construction: the offset has not moved, so either the server
    // never saw the request, or it saw it and answers with the offset it holds.
    UploadState state = mid_upload(300);
    state.in_flight_off = 300;
    state.in_flight_len = 100;

    const Step step = on_response(state, failure(Error{ErrorCode::Timeout}), config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(step.request.off == 300);
    REQUIRE(step.request.length == 100);
    REQUIRE_FALSE(step.request.first_packet);
    REQUIRE(state.retries == 1);
}

TEST_CASE("a retransmitted first packet stays a first packet", "[upload][session]")
{
    UploadState state;
    const Step first = plan_next(state, config());

    const Step step = on_response(state, failure(Error{ErrorCode::Timeout}), config());

    REQUIRE(step.request == first.request);
}

TEST_CASE("retransmissions are bounded", "[upload][session]")
{
    UploadState state = mid_upload(300);
    const UploadConfig cfg = config();

    for (std::uint32_t i = 0; i < cfg.max_chunk_retries; ++i) {
        const Step step = on_response(state, failure(Error{ErrorCode::Timeout}), cfg);
        INFO("retry " << i);
        REQUIRE(step.action == Action::SendChunk);
    }

    const Step step = on_response(state, failure(Error{ErrorCode::Timeout}), cfg);
    REQUIRE(step.action == Action::Fail);
    REQUIRE(step.error.code() == ErrorCode::Timeout);
}

TEST_CASE("a busy or out-of-memory device is retried", "[upload][session]")
{
    // The two device errors that mean "ask again shortly" rather than "stop".
    for (const SmpError code : {SmpError::Busy, SmpError::NoMemory}) {
        UploadState state = mid_upload(300);
        const Error error{ErrorCode::ProtocolError,
                          MgmtError::smp(static_cast<std::uint16_t>(code))};

        const Step step = on_response(state, failure(error), config());

        INFO("smp error " << static_cast<int>(code));
        REQUIRE(step.action == Action::SendChunk);
        REQUIRE(state.retries == 1);
    }
}

TEST_CASE("any other device error stops the upload at once", "[upload][session]")
{
    UploadState state = mid_upload(300);
    const Error error{ErrorCode::ProtocolError, MgmtError::scoped(Group::Image, 31)};

    const Step step = on_response(state, failure(error), config());

    REQUIRE(step.action == Action::Fail);
    REQUIRE(step.error.code() == ErrorCode::ProtocolError);
    REQUIRE(state.retries == 0);
}

TEST_CASE("a disconnect suspends the upload without consuming a retry", "[upload][session]")
{
    UploadState state = mid_upload(300);

    const Step step = on_response(state, failure(Error{ErrorCode::Disconnected}), config());

    REQUIRE(step.action == Action::Suspend);
    REQUIRE(step.error.code() == ErrorCode::Disconnected);
    REQUIRE(state.phase == Phase::Suspended);
    REQUIRE(state.retries == 0);
    // The session is still good: resume() picks it up from here.
    REQUIRE(state.confirmed_off == 300);
}

TEST_CASE("a suspended session refuses to plan more work until resumed", "[upload][session]")
{
    UploadState state = mid_upload(300);
    static_cast<void>(on_response(state, failure(Error{ErrorCode::Disconnected}), config()));

    const Step step = plan_next(state, config());

    REQUIRE(step.action == Action::Fail);
    REQUIRE(step.error.code() == ErrorCode::InvalidState);
}

TEST_CASE("progress resets the retry budget", "[upload][session]")
{
    UploadState state = mid_upload(300);

    static_cast<void>(on_response(state, failure(Error{ErrorCode::Timeout}), config()));
    REQUIRE(state.retries == 1);

    static_cast<void>(on_response(state, offset(400), config()));
    REQUIRE(state.retries == 0);
}

// ---------------------------------------------------------------------------
// Resume
// ---------------------------------------------------------------------------

TEST_CASE("a resume adopts the device's offset without counting a stall", "[upload][session]")
{
    // The device answering a first packet with the offset it already holds is
    // a successful resume, not a server that has stopped advancing -- so it
    // must not spend the no-progress budget even when it equals what we had.
    UploadState state = mid_upload(500);
    state.first_packet_pending = true;
    const Step planned = plan_next(state, config());
    REQUIRE(planned.request.first_packet);
    REQUIRE(planned.request.off == 0);

    const Step step = on_response(state, offset(500), config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(step.request.off == 500);
    REQUIRE_FALSE(step.request.first_packet);
    REQUIRE(state.consecutive_no_progress == 0);
}

TEST_CASE("a resume asks again with a first packet at offset zero", "[upload][session]")
{
    // Whatever the device holds, the way to find out is to ask: a first packet
    // carrying the same sha, whose answer is adopted (protocol-notes section 6,
    // rule 6).
    UploadState state = mid_upload(300);
    static_cast<void>(on_response(state, failure(Error{ErrorCode::Disconnected}), config()));

    const Step step = resume(state, config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(step.request.first_packet);
    REQUIRE(step.request.off == 0);
    REQUIRE(step.request.length == kChunk);
    // Recorded as sent, so a timeout on it retransmits the first packet.
    REQUIRE(state.phase == Phase::Sending);
    REQUIRE(state.in_flight_first_packet);
}

TEST_CASE("a resume clears the per-attempt budgets and keeps the session's history",
          "[upload][session]")
{
    UploadState state = mid_upload(300);
    state.retries = 2;
    state.consecutive_no_progress = 3;
    state.restarts = 1;
    static_cast<void>(on_response(state, failure(Error{ErrorCode::Disconnected}), config()));

    static_cast<void>(resume(state, config()));

    REQUIRE(state.retries == 0);
    REQUIRE(state.consecutive_no_progress == 0);
    // One restart budget for the whole upload, across every resume.
    REQUIRE(state.restarts == 1);
    // Bytes this session moved still rule out "already present" (A19).
    REQUIRE(state.progressed);
    // Kept until the device answers the first packet, which is authoritative.
    REQUIRE(state.confirmed_off == 300);
}

TEST_CASE("a resumed transfer that the device already finished is not already present",
          "[upload][session]")
{
    // The session moved bytes before the link dropped, so a first packet the
    // device answers with the whole image is the transfer completing, not the
    // server's already-present check (protocol-notes A19).
    UploadState state = mid_upload(900);
    static_cast<void>(on_response(state, failure(Error{ErrorCode::Disconnected}), config()));
    const Step planned = resume(state, config());

    const Step step = on_response(state, offset(kImageSize), config());

    REQUIRE(step.action == Action::Complete);
    REQUIRE_FALSE(step.completed_on_first_packet);
}

TEST_CASE("only a suspended session can be resumed", "[upload][session]")
{
    SECTION("one still sending")
    {
        UploadState state = mid_upload(300);

        const Step step = resume(state, config());

        REQUIRE(step.action == Action::Fail);
        REQUIRE(step.error.code() == ErrorCode::InvalidState);
        REQUIRE(state.phase == Phase::Sending);
    }
    SECTION("one that failed")
    {
        UploadState state = mid_upload(300);
        const Error error{ErrorCode::ProtocolError, MgmtError::scoped(Group::Image, 31)};
        static_cast<void>(on_response(state, failure(error), config()));
        REQUIRE(state.phase == Phase::Failed);

        const Step step = resume(state, config());

        REQUIRE(step.action == Action::Fail);
        REQUIRE(step.error.code() == ErrorCode::InvalidState);
        REQUIRE(state.phase == Phase::Failed);
    }
}

TEST_CASE("a resume onto a lower offset is still adopted", "[upload][session]")
{
    UploadState state = mid_upload(800);
    state.first_packet_pending = true;
    const Step planned = plan_next(state, config());

    const Step step = on_response(state, offset(200), config());

    REQUIRE(step.action == Action::SendChunk);
    REQUIRE(state.confirmed_off == 200);
    REQUIRE(state.consecutive_no_progress == 0);
}

// ---------------------------------------------------------------------------
// Chunk sizing
// ---------------------------------------------------------------------------

TEST_CASE("the first-packet overhead is the encoded envelope", "[upload][sizing]")
{
    // Hand-derived from the CBOR grammar rather than from the encoder:
    //   A5                          map(5)
    //   65 "image" 00               key + uint 0
    //   63 "len"   19 03 E8         key + uint 1000 (two-byte)
    //   63 "off"   00               key + uint 0
    //   63 "sha"   58 20 <32>       key + bstr(32)
    //   64 "data"  <header>         key + the byte-string header for the chunk
    // = 1 + 6+1 + 4+3 + 4+1 + 4+2+32 + 5 = 63, plus a 2-byte data header for
    // a 512-byte chunk.
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};

    REQUIRE(first_packet_overhead(fields) == 63 + 3);
}

TEST_CASE("the overhead grows with the fields the packet carries", "[upload][sizing]")
{
    const FirstPacketFields bare{
        .image_size = 1000, .image = 0, .sha = std::nullopt, .upgrade_only = false};
    const FirstPacketFields hashed{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    const FirstPacketFields upgrading{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = true};
    const FirstPacketFields large{
        .image_size = 1000000, .image = 1, .sha = Hash{}, .upgrade_only = true};

    REQUIRE(first_packet_overhead(bare) < first_packet_overhead(hashed));
    REQUIRE(first_packet_overhead(hashed) < first_packet_overhead(upgrading));
    REQUIRE(first_packet_overhead(upgrading) < first_packet_overhead(large));
}

TEST_CASE("with no opinions the budget is the conservative default", "[upload][sizing]")
{
    // A8: a device without the mcumgr-params command is normal, and 256 is the
    // safe assumption (docs/protocol-notes.md section 8).
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    const ChunkBudget budget;

    const auto size = compute_chunk_size(budget, fields);

    REQUIRE(size.has_value());
    REQUIRE(*size == 256 - 8 - first_packet_overhead(fields));
}

TEST_CASE("each of the three limits can win", "[upload][sizing]")
{
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    const std::size_t overhead = 8 + first_packet_overhead(fields);

    SECTION("the device's buffer")
    {
        ChunkBudget budget;
        budget.server_buf_size = 200;
        budget.transport_max_message_size = 4096;
        const auto size = compute_chunk_size(budget, fields);
        REQUIRE(size.has_value());
        REQUIRE(*size == 200 - overhead);
    }
    SECTION("the transport")
    {
        ChunkBudget budget;
        budget.server_buf_size = 4096;
        budget.transport_max_message_size = 180;
        const auto size = compute_chunk_size(budget, fields);
        REQUIRE(size.has_value());
        REQUIRE(*size == 180 - overhead);
    }
    SECTION("smply's own cap")
    {
        ChunkBudget budget;
        budget.server_buf_size = 4096;
        budget.transport_max_message_size = 4096;
        const auto size = compute_chunk_size(budget, fields);
        REQUIRE(size.has_value());
        REQUIRE(*size == smply::limits::kUploadChunkMax);
    }
}

TEST_CASE("a transport with no opinion does not shrink the budget", "[upload][sizing]")
{
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    ChunkBudget budget;
    budget.server_buf_size = 512;
    budget.transport_max_message_size = 0; // "no opinion"

    const auto size = compute_chunk_size(budget, fields);

    REQUIRE(size.has_value());
    REQUIRE(*size == 512 - 8 - first_packet_overhead(fields));
}

TEST_CASE("a budget too small for 32 bytes of payload is refused", "[upload][sizing]")
{
    // Rule 2: the server rejects a first chunk that does not carry the whole
    // 32-byte MCUboot header, so a smaller chunk could never succeed -- failing
    // beats looping.
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    ChunkBudget budget;
    budget.server_buf_size = 8 + static_cast<std::uint32_t>(first_packet_overhead(fields)) + 31;

    const auto size = compute_chunk_size(budget, fields);

    REQUIRE_FALSE(size.has_value());
    REQUIRE(size.error().code() == ErrorCode::MessageTooLarge);
}

TEST_CASE("a budget of exactly 32 bytes of payload is accepted", "[upload][sizing]")
{
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    ChunkBudget budget;
    budget.server_buf_size = 8 + static_cast<std::uint32_t>(first_packet_overhead(fields)) + 32;

    const auto size = compute_chunk_size(budget, fields);

    REQUIRE(size.has_value());
    REQUIRE(*size == smply::limits::kUploadChunkMin);
}

TEST_CASE("a budget smaller than the overhead is refused", "[upload][sizing]")
{
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    ChunkBudget budget;
    budget.server_buf_size = 8;

    const auto size = compute_chunk_size(budget, fields);

    REQUIRE_FALSE(size.has_value());
    REQUIRE(size.error().code() == ErrorCode::MessageTooLarge);
}

// ADR-0024, protocol-notes section 9 A25: over serial the device's buffer holds
// the 2-byte length prefix and 2-byte CRC as well as the message, so the
// transport's per-message overhead comes off the device's buffer -- and only
// off that.

TEST_CASE("the transport's message overhead is taken from the device's buffer",
          "[upload][sizing][overhead]")
{
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    ChunkBudget budget;
    budget.server_buf_size = 200;
    budget.transport_max_message_size = 4096;
    budget.transport_message_overhead = 4;

    const auto size = compute_chunk_size(budget, fields);

    REQUIRE(size.has_value());
    REQUIRE(*size == 200 - 4 - 8 - first_packet_overhead(fields));
}

TEST_CASE("the overhead also comes off the default that stands in for the device's buffer",
          "[upload][sizing][overhead]")
{
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    ChunkBudget budget;
    budget.transport_message_overhead = 4;

    const auto size = compute_chunk_size(budget, fields);

    REQUIRE(size.has_value());
    REQUIRE(*size == 256 - 4 - 8 - first_packet_overhead(fields));
}

TEST_CASE("the overhead does not shrink a budget the transport itself bounds",
          "[upload][sizing][overhead]")
{
    // max_message_size() is already a limit on the SMP message; taking the
    // overhead off it too would double-count.
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    ChunkBudget budget;
    budget.server_buf_size = 4096;
    budget.transport_max_message_size = 180;
    budget.transport_message_overhead = 4;

    const auto size = compute_chunk_size(budget, fields);

    REQUIRE(size.has_value());
    REQUIRE(*size == 180 - 8 - first_packet_overhead(fields));
}

TEST_CASE("a device buffer that fits 32 bytes only without the overhead is refused",
          "[upload][sizing][overhead]")
{
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    const auto exactly_32 = 8 + static_cast<std::uint32_t>(first_packet_overhead(fields)) + 32;
    ChunkBudget budget;
    budget.transport_message_overhead = 4;

    SECTION("four bytes more than 32 bytes of payload needs is enough")
    {
        budget.server_buf_size = exactly_32 + 4;
        const auto size = compute_chunk_size(budget, fields);
        REQUIRE(size.has_value());
        REQUIRE(*size == smply::limits::kUploadChunkMin);
    }
    SECTION("one byte fewer is not")
    {
        budget.server_buf_size = exactly_32 + 3;
        const auto size = compute_chunk_size(budget, fields);
        REQUIRE_FALSE(size.has_value());
        REQUIRE(size.error().code() == ErrorCode::MessageTooLarge);
    }
}

TEST_CASE("an overhead larger than the device's buffer is refused, not wrapped",
          "[upload][sizing][overhead]")
{
    // A device-supplied buf_size is untrusted; subtracting from it must not
    // underflow into a huge budget.
    const FirstPacketFields fields{
        .image_size = 1000, .image = 0, .sha = Hash{}, .upgrade_only = false};
    ChunkBudget budget;
    budget.server_buf_size = 2;
    budget.transport_message_overhead = 4;

    const auto size = compute_chunk_size(budget, fields);

    REQUIRE_FALSE(size.has_value());
    REQUIRE(size.error().code() == ErrorCode::MessageTooLarge);
}

// ---------------------------------------------------------------------------
// A whole upload, driven by hand
// ---------------------------------------------------------------------------

TEST_CASE("a clean upload walks to completion", "[upload][session]")
{
    // The happy path, with the server acknowledging exactly what it was sent.
    // Also pins that no offset is ever computed here: every advance comes from
    // the response.
    const UploadConfig cfg = config();
    UploadState state;

    Step step = plan_next(state, cfg);
    std::uint64_t served = 0;
    int requests = 0;

    while (step.action == Action::SendChunk) {
        ++requests;
        REQUIRE(requests < 100);
        served = step.request.off + step.request.length;
        step = on_response(state, offset(served), cfg);
    }

    REQUIRE(step.action == Action::Complete);
    REQUIRE(state.confirmed_off == kImageSize);
    REQUIRE(requests == 10);
}
