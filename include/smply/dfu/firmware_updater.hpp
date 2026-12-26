// SPDX-License-Identifier: Apache-2.0
#ifndef SMPLY_DFU_FIRMWARE_UPDATER_HPP
#define SMPLY_DFU_FIRMWARE_UPDATER_HPP

/// \file
/// The end-to-end firmware update, and the reset/reconnect protocol it needs
/// the application to take part in.
///
/// Everything below this class is a single command or a single transfer.
/// `FirmwareUpdater` is what decides the *order*: query the device's buffer
/// budget and its MCUboot mode, read its slot table, upload, mark the new image for test, reset,
/// wait for the link to come back, check what booted, and confirm.
///
/// **It never touches a connection** (ADR-0004). A reset drops the link by
/// design, and re-establishing it is the application's job: the updater emits
/// `ReconnectRequired`, the application reconnects, calls
/// `SmpClient::rebind_transport()` and then `resume_after_reconnect()`.
///
/// **The default mode does not finish on its own** (ADR-0014). MCUboot reverts
/// an unconfirmed image on the next reset, and that window is the only chance
/// anybody gets to decide the update worked. `TestThenConfirm` stops there and
/// emits `ConfirmationRequired`; the application validates however it likes and
/// calls `confirm()`. An unattended caller wants `ConfirmImmediately`, which
/// runs the same sequence without asking.
///
/// **Threading and lifetime.** As everywhere: one client context, and a
/// callback never runs inside the call that started the operation
/// (ADR-0003). The event callback runs from `SmpClient::poll()` or from
/// `on_bytes()`, so whatever it captures must outlive the client, both groups
/// **and** this updater -- all of which complete outstanding work in their
/// destructors. Declare it first.
///
/// **One pump.** The updater has deadlines of its own -- the reconnect grace,
/// the apply poll, the apply timeout -- and they run from the client's
/// `poll()`: constructing the updater attaches it to its client, and
/// `SmpClient::next_deadline()` includes them (ADR-0027). The application pumps
/// the client and nothing else.

#include "smply/bytes.hpp"
#include "smply/clock.hpp"
#include "smply/error.hpp"
#include "smply/groups/image.hpp"
#include "smply/groups/os.hpp"
#include "smply/image_source.hpp"
#include "smply/result.hpp"
#include "smply/smp_client.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace smply {

/// How far to take the update.
enum class UpdateMode : std::uint8_t
{
    /// Upload, test-boot, then **stop and ask** (ADR-0014). The application
    /// decides whether the new image is good and calls `confirm()`. If it never
    /// does, the device reverts on its next reset.
    TestThenConfirm,

    /// The same sequence, confirmed automatically. For an unattended updater,
    /// where nothing is going to validate the new image anyway.
    ConfirmImmediately,

    /// Stop once the device holds the image. Activation is left entirely to the
    /// caller.
    UploadOnly,
};

/// Where an update has got to.
///
/// Exposed because a user interface wants to say what is happening, and because
/// a failure report is far more useful with the state it failed in.
enum class UpdateState : std::uint8_t
{
    Idle,
    QueryingParameters, ///< OS mcumgr-params; `NotSupported` is fine (A8).
    QueryingBootloader, ///< OS bootloader info, `mode`; no answer is fine (ADR-0025).
    InspectingImages,   ///< Image get-state: what does the device hold?
    Planning,           ///< Decide whether anything needs uploading at all.
    Uploading,
    VerifyingUpload,      ///< Get-state: is the target hash in a slot?
    MarkingForTest,       ///< Set-state{hash}: swap it in on the next boot.
    Resetting,            ///< OS reset. Acceptance, not completion.
    AwaitingDisconnect,   ///< The link should drop; a grace timer bounds the wait.
    AwaitingReconnect,    ///< The application's turn.
    VerifyingBooted,      ///< Get-state: did it boot ours, or revert?
    AwaitingDeviceApply,  ///< Polling get-state until the device runs its images on trial.
    AwaitingConfirmation, ///< `TestThenConfirm` only: waiting for `confirm()`.
    Confirming,           ///< Set-state{confirm}.
    VerifyingConfirmed,   ///< Get-state: is it confirmed?
    AwaitingDeviceCommit, ///< Polling get-state until the device committed its images.
    Completed,
    Failed,
    Cancelled,
};

/// A short, stable name for a state. Never allocates.
[[nodiscard]] std::string_view to_string(UpdateState state) noexcept;

/// True for `Completed`, `Failed` and `Cancelled`.
[[nodiscard]] constexpr bool is_terminal(UpdateState state) noexcept
{
    return state == UpdateState::Completed || state == UpdateState::Failed ||
           state == UpdateState::Cancelled;
}

/// Where `UpdateReport::bootloader_mode` came from (ADR-0025).
enum class ModeSource : std::uint8_t
{
    /// The device answered the bootloader-information `mode` query.
    Reported,
    /// The device gave no answer, and the plan's `fallback_mode` was used.
    Supplied,
    /// Neither: the mode is unknown, and the update ran as it always has, as
    /// for a device that swaps with revert.
    Assumed,
};

/// Why an update was refused before anything was sent (ADR-0025). The update
/// ends with `ErrorCode::UpdateRefused`, and the device is untouched.
enum class Refusal : std::uint8_t
{
    /// The bootloader mode cannot revert an update, and the plan did not set
    /// `allow_no_revert`: upgrade-only (overwrite), or direct-XIP without
    /// revert. `UploadOnly` promises no revert, so it is never refused for this.
    /// Accepted, direct-XIP without revert sends no set-state at all: it
    /// uploads, resets, and succeeds when the device runs the new image.
    RevertUnavailable,
    /// The device prevents downgrades, and the image is older than the one it
    /// runs.
    Downgrade,
    /// The bootloader mode needs an update path smply does not have: single
    /// slot, the firmware loader, RAM load, single-slot RAM load.
    UnsupportedMode,
    /// More than one image, and a mode whose image group handles only one:
    /// either direct-XIP mode (docs/protocol-notes.md section 7).
    MultiImageUnsupported,
};

/// A short, stable name for a refusal. Never allocates.
[[nodiscard]] std::string_view to_string(Refusal refusal) noexcept;

/// Who commits an image once it is in place (ADR-0021).
enum class CommitBy : std::uint8_t
{
    /// smply: it is marked for test, verified after the reset, and confirmed
    /// by hash after the confirmation window. The ordinary update.
    Client,

    /// The device: smply stages and marks it, then waits in
    /// `AwaitingDeviceApply` until the device reports it running on trial, and
    /// never confirms it. The device commits it when smply confirms the
    /// `Client` images, and smply waits for that in `AwaitingDeviceCommit`
    /// (ADR-0022). What each state looks like is the device contract in
    /// docs/multi-image.md.
    Device,
};

/// One image of a multi-image update.
struct ImageTarget
{
    /// The image number on the device: 0 is the running application.
    std::uint32_t image = 0;
    /// The firmware file. Not owned; must outlive the update.
    ImageSource* source = nullptr;
    CommitBy commit = CommitBy::Client;
    /// Direct-XIP only: a second build of the same image, linked for the
    /// image's secondary slot (`2n + 1`), with `source` then the build for its
    /// primary slot (`2n`). The updater sends the one for the slot the device
    /// is not running from, and counts the image as already present when
    /// either build is in its own slot (ADR-0025). On a device that does not
    /// report a direct-XIP mode, the update fails with
    /// `ErrorCode::InvalidArgument` before anything is sent. Not owned; must
    /// outlive the update.
    ImageSource* secondary_source = nullptr;
};

/// What to do, and how.
struct UpdatePlan
{
    UpdateMode mode = UpdateMode::TestThenConfirm;

    /// The MCUboot mode to assume when the device does not report one: it
    /// lacks the bootloader-information command, has no answer to the `mode`
    /// query, or reports `-1` or a number smply does not know (ADR-0025). A
    /// mode the device does report always wins over this. `Unknown`, like no
    /// value, means "assume nothing".
    std::optional<McubootMode> fallback_mode;

    /// Accept an update the bootloader cannot revert (ADR-0025). Without it,
    /// `TestThenConfirm` and `ConfirmImmediately` are refused on an
    /// upgrade-only or a direct-XIP-without-revert device, because the trial
    /// they promise does not exist there. With it, the update runs, and the
    /// image is permanent once the device boots it. Direct-XIP boots it only
    /// if its version is higher than the running one's.
    bool allow_no_revert = false;

    /// Refuse an image older than the one the device runs, when the device
    /// reports downgrade prevention (`BootloaderMode::no_downgrade`). MCUboot
    /// would erase it at the reset, after the whole transfer. The comparison is
    /// MCUboot's: major, minor and revision, never the build number, and an
    /// equal version passes (docs/protocol-notes.md section 7). Turn it off for
    /// a device whose flag is known to be wrong; the device still decides.
    bool check_downgrade = true;

    /// Passed through to `ImageManagement::upload`. `sha` and `server_buf_size`
    /// are filled in by the updater when absent -- it computes the first from
    /// the source and learns the second from the device.
    ///
    /// For the single-image `start()`, `upload.image` is also the image the
    /// rest of the update inspects, marks and confirms: there is one image
    /// number for the whole update, not one for the transfer and another for
    /// everything after it. The image-list `start()` replaces it with each
    /// target's `image`. The confirm names
    /// the image by hash, because a hashless confirm reaches only the device's
    /// running image. Confirming image >= 1 is refused unless the device is
    /// built to allow it (docs/protocol-notes.md section 9, A27).
    UploadOptions upload{};

    /// Skip the transfer when the device already holds this image, recognised
    /// by its MCUboot hash TLV in the slot table already read.
    ///
    /// Turning it off costs one round trip rather than the whole transfer: the
    /// server runs the same check itself on the first packet and answers
    /// "complete" (docs/protocol-notes.md section 6, rule 9a).
    bool skip_if_already_present = true;

    /// How long to wait for the link to drop after a reset is accepted, before
    /// carrying on regardless. The verify step is the real check.
    Duration disconnect_grace = std::chrono::seconds{10};

    /// Passed to the application in `ReconnectRequired`, as a hint about how
    /// long to wait before its first attempt.
    Duration reconnect_hint = std::chrono::seconds{3};

    /// How long to wait, after the reset, for the device to apply every
    /// `CommitBy::Device` image -- and, separately, after the confirm, for it
    /// to commit them. While the link is down the application's reconnect
    /// policy bounds the wait instead, so size that for the same outage. Size it for the slowest
    /// apply: on a coordinating MCU that is a whole image sent to the second MCU over its link,
    /// plus that MCU's reboot (docs/multi-image.md).
    Duration apply_timeout = std::chrono::minutes{5};

    /// How often to read the device's image state while waiting for it to
    /// apply. Must be positive when any image is `CommitBy::Device`.
    Duration apply_poll_interval = std::chrono::seconds{2};
};

/// What an update did to one of its images.
struct ImageReport
{
    std::uint32_t image = 0;
    CommitBy commit = CommitBy::Client;
    /// The image-state hash of this image's file.
    ImageHash target_hash;
    std::uint64_t bytes_transferred = 0;
    /// The device already held the image, so nothing was transferred.
    bool upload_skipped = false;
    /// The global slot that holds the image, once the device has reported it
    /// there. The device picks it: the secondary slot ordinarily, and under
    /// direct-XIP whichever slot is not running (ADR-0025). A direct-XIP image
    /// must be linked for this slot's address.
    std::optional<std::uint32_t> upload_slot;
    /// `Client` only: the bootloader booted the old image, not this one.
    /// MCUboot reverted an unconfirmed trial, or, under direct-XIP, chose the
    /// old slot because the new image did not qualify.
    bool rolled_back = false;
    /// `Device` only: the device reported the image applied, running on trial.
    bool applied = false;
    /// `Device` only: the device reported the image committed.
    bool committed = false;
};

/// What an update did, however it ended.
///
/// Every field but `images` sums up all the images of the update, and for a
/// single-image update describes that image.
struct UpdateReport
{
    UpdateState final_state = UpdateState::Idle;
    /// Bytes transferred, over every image.
    std::uint64_t bytes_transferred = 0;
    /// True when every transfer was skipped because the device already held
    /// the image -- by the pre-flight check or by the server's own (rule 9a).
    bool upload_skipped = false;

    /// The image-state hash of the first image's file, once it has been read.
    std::optional<ImageHash> target_hash;
    /// The last slot table read from the device.
    std::optional<ImageState> final_device_state;

    /// Why it failed. Set exactly when `final_state` is `Failed`.
    std::optional<Error> cause;

    /// The bootloader booted the **old** image, for at least one image: MCUboot
    /// reverted an unconfirmed trial (docs/protocol-notes.md section 7), or a
    /// direct-XIP bootloader kept the old slot (ADR-0025).
    bool rolled_back = false;

    /// The first image's `ImageReport::upload_slot`.
    std::optional<std::uint32_t> upload_slot;

    /// The device holds a swapped-in image that nobody confirmed, so it will
    /// revert on its next reset.
    ///
    /// Set when an update ends in the confirmation window -- cancelled there,
    /// or refused by the device. It is the difference between "nothing
    /// happened" and "something will happen when this device next restarts",
    /// which a caller must be able to tell apart.
    ///
    /// A multi-image update whose `Device` image was not applied ends here
    /// too: its `Client` images are left unconfirmed, so they revert.
    bool revert_pending = false;

    /// The MCUboot mode the update ran under, and where it came from
    /// (ADR-0025). `Unknown` exactly when `mode_source` is `Assumed`.
    McubootMode bootloader_mode = McubootMode::Unknown;
    ModeSource mode_source = ModeSource::Assumed;

    /// Why the update was refused. Set exactly when `cause` is
    /// `ErrorCode::UpdateRefused`; the device was not changed.
    std::optional<Refusal> refusal;

    /// One entry per image, in the order the update was given them.
    std::vector<ImageReport> images;
};

/// The update moved from one state to another.
struct UpdateStateChanged
{
    UpdateState from{};
    UpdateState to{};
};

/// The reset was accepted and the link is about to drop. Stop treating a
/// disconnection as an error.
struct DisconnectExpected
{};

/// Re-establish the link, call `SmpClient::rebind_transport()`, then
/// `FirmwareUpdater::resume_after_reconnect()`.
struct ReconnectRequired
{
    /// How long to wait before the first attempt (`UpdatePlan::reconnect_hint`).
    Duration hint{};
};

/// The device is running the new image, unconfirmed. Validate it and call
/// `confirm()`, or `cancel()` to let it revert (ADR-0014).
struct ConfirmationRequired
{};

/// The update is over. Nothing is emitted after this.
struct UpdateFinished
{
    /// The report on success. On failure, the `Error` that ended the update;
    /// `FirmwareUpdater::report()` still has the full report, the same one a
    /// success would have carried.
    Result<UpdateReport> result;
};

/// What the updater tells the application: exactly one of these.
///
/// Upload progress arrives as `UploadProgress` itself. A `std::variant`, so a
/// handler cannot read a field that belongs to another kind of event, and a
/// `std::visit` over it fails to compile when a kind is not handled:
/// \code
///     updater.start(source, plan, [&](const UpdateEvent& event) {
///         std::visit(smply::overloaded{
///             [&](const UpdateStateChanged& e) { show(e.to); },
///             [&](const UploadProgress& p) { show(p.transferred, p.total); },
///             [&](const DisconnectExpected&) {},
///             [&](const ReconnectRequired& e) { schedule_reconnect(e.hint); },
///             [&](const ConfirmationRequired&) { validate_then_confirm(); },
///             [&](const UpdateFinished& e) { done(e.result); },
///         }, event);
///     });
/// \endcode
using UpdateEvent = std::variant<UpdateStateChanged, UploadProgress, DisconnectExpected,
                                 ReconnectRequired, ConfirmationRequired, UpdateFinished>;

/// Combines lambdas into one visitor for `std::visit`, as in the `UpdateEvent`
/// example above.
template<class... Handlers>
struct overloaded : Handlers...
{
    using Handlers::operator()...;
};

/// Deduction guide. C++20 deduces this by itself, but not every supported
/// compiler implements that yet (ADR-0001 names the minimum versions).
template<class... Handlers>
overloaded(Handlers...) -> overloaded<Handlers...>;

/// Invoked for every event, on the client context.
using UpdateEventCallback = std::function<void(const UpdateEvent&)>;

/// Runs one update at a time over an existing client.
///
/// Non-copyable and non-movable: its callbacks capture a pointer to it.
class FirmwareUpdater
{
public:
    /// \param client The client; must outlive this updater, as must \p image
    ///               and \p os. The updater's deadlines join its `poll()`
    ///               from here on (ADR-0027).
    FirmwareUpdater(SmpClient& client, ImageManagement& image, OsManagement& os) noexcept;

    FirmwareUpdater(const FirmwareUpdater&) = delete;
    FirmwareUpdater(FirmwareUpdater&&) = delete;
    FirmwareUpdater& operator=(const FirmwareUpdater&) = delete;
    FirmwareUpdater& operator=(FirmwareUpdater&&) = delete;

    /// Completes a running update with `Cancelled` before returning, so no
    /// event can fire afterwards. Like `~SmpClient`, that means a callback runs
    /// during destruction -- see the file comment.
    ~FirmwareUpdater();

    /// Begins an update.
    ///
    /// \param source The firmware file. Must outlive the update.
    /// \return `InvalidState` if an update is already running, or
    ///         `InvalidArgument` for a plan that cannot be honoured. No event
    ///         is emitted from inside this call; the first arrives on the next
    ///         `SmpClient::poll()`.
    [[nodiscard]] Result<void> start(ImageSource& source, const UpdatePlan& plan,
                                     UpdateEventCallback on_event);

    /// Begins an update of several images of one device, with one reset
    /// (ADR-0021).
    ///
    /// Every image is uploaded and marked for test in the order given, then
    /// the device is reset once. `Client` images must then be running their
    /// target; `Device` images are waited for until the device reports them
    /// applied (docs/multi-image.md). Only then are the `Client` images
    /// confirmed -- after the confirmation window, as for a single image. If a
    /// `Device` image is not applied, nothing is confirmed and the update
    /// fails with `revert_pending`.
    ///
    /// Each target's `image` replaces `plan.upload.image`. The list is copied.
    ///
    /// \return `InvalidArgument` for an empty list, a null source, an image
    ///         number given twice, a `plan.upload.sha` with more than one
    ///         image (it describes one file), or a `Device` image with a
    ///         non-positive `apply_poll_interval`; otherwise as the
    ///         single-image `start()`.
    [[nodiscard]] Result<void> start(std::span<const ImageTarget> targets, const UpdatePlan& plan,
                                     UpdateEventCallback on_event);

    /// Approves the new image after `ConfirmationRequired`.
    ///
    /// The approval is remembered for the rest of the update. If the link or
    /// the device's answer is lost around the confirm, a `ReconnectRequired`
    /// may follow, and the device is read again and, if needed, confirmed
    /// again without a second `ConfirmationRequired` (ADR-0023).
    ///
    /// \return `InvalidState` unless the update is in `AwaitingConfirmation`.
    [[nodiscard]] Result<void> confirm();

    /// Abandons the update. The callback receives `Cancelled` on the next
    /// `SmpClient::poll()`. Nothing already written to the device is undone -- if a swap
    /// was scheduled, the report says a revert is pending.
    void cancel() noexcept;

    /// Continues after the application has re-established the link and called
    /// `SmpClient::rebind_transport()`.
    ///
    /// \return `InvalidState` unless the update is in `AwaitingReconnect`.
    [[nodiscard]] Result<void> resume_after_reconnect();

    /// Tells the updater the application has given up reconnecting. Terminal.
    void reconnect_failed(Error error);

    [[nodiscard]] UpdateState state() const noexcept;

    /// The report as the update has written it so far.
    ///
    /// While an update runs, the per-image outcomes and the summary fields
    /// derived from them are live: an image's `bytes_transferred` appears once
    /// its upload finishes, for example. `final_state`, `target_hash` and
    /// `final_device_state` are known only at the end: they keep their default
    /// values until the update is terminal, and are filled in just before
    /// `UpdateFinished` is emitted, whose result is this same report. It
    /// starts afresh when `start()` accepts an update, and is kept unchanged
    /// after the update ends. Before any update it is default.
    [[nodiscard]] const UpdateReport& report() const noexcept;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace smply

#endif // SMPLY_DFU_FIRMWARE_UPDATER_HPP
