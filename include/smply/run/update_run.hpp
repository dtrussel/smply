// SPDX-License-Identifier: Apache-2.0
#ifndef SMPLY_RUN_UPDATE_RUN_HPP
#define SMPLY_RUN_UPDATE_RUN_HPP

/// \file
/// Starts an update and drives it to its end: the loop every application used
/// to write for itself.
///
/// `FirmwareUpdater` deliberately leaves two jobs to the application --
/// re-establishing the link after the device reboots, and deciding whether the
/// new image is good -- and leaves the pump to it as well, because the core
/// owns no clock and starts no thread (ADR-0004). So every caller wrote the
/// same loop: a set of pending flags, an event visitor that only set them, a
/// turn of deliver and poll, a reconnect episode around `ReconnectPolicy`, a
/// confirm step, and a wait on the right deadline. The ordering rules that make that loop correct
/// live here now, once:
///
/// * a hook is **never** called from inside `poll()` or any other library
///   callback: events are noted, and acted on after the poll returns, so a
///   hook may block, sleep and reopen ports;
/// * on `ReconnectRequired`, one `ReconnectPolicy` episode: wait, ask the
///   application for a link, and on success `SmpClient::rebind_transport()`
///   **before** `FirmwareUpdater::resume_after_reconnect()`;
/// * on exhaustion, or when the application gives up, the updater is told
///   (`reconnect_failed()`), or it would wait for ever;
/// * the wait is on the earlier of the client's deadline -- which includes the
///   updater's (ADR-0027) -- and the overall one, and it wakes even when there
///   is none, so the overall deadline stays reachable while the library waits
///   on the application.
///
/// * the run starts the update itself, with its own event handler, so no
///   caller can start one with another handler and leave the run deaf;
/// * a call the updater refuses mid-run -- `confirm()` or
///   `resume_after_reconnect()`, which only a bug can cause -- cancels the
///   update and ends the run as `ErrorCode::Internal`, rather than leaving the
///   update waiting for a call that never comes.
///
/// The application keeps what differs between products: building the client,
/// the groups and the updater, the image list and the plan, and three hooks --
/// open a link, approve the image, observe events.
///
/// Part of `smply::run`, a separate installed target that `libsmply` never
/// links (ADR-0027). It runs on the application's client context -- the thread
/// that calls `run()` -- and reads time only through `UpdateWait`.
///
/// \code
/// DispatcherWait wait;
/// Dispatcher inbound{wait.waker()};
/// wait.deliver_from(inbound);
/// // ... links, then client, groups and updater, as the lifetime rules say ...
/// UpdateRun run{client, updater, wait, settings, UpdateRunHooks{
///     .open_link = [&](const ReconnectAttempt&) { return reopen(); },
///     .approve = [&] { return self_test() ? Approval::Confirm : Approval::Stop; },
///     .observe = [&](const UpdateEvent& event) { print(event); },
/// }};
/// const UpdateRunOutcome outcome = run.run(source, plan);
/// \endcode

#include "smply/clock.hpp"
#include "smply/dfu/firmware_updater.hpp"
#include "smply/error.hpp"
#include "smply/result.hpp"
#include "smply/run/reconnect_policy.hpp"
#include "smply/smp_client.hpp"
#include "smply/transport.hpp"

#include "smply/image_source.hpp"

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace smply {

/// The seam the run waits through. Two adapters: `DispatcherWait`, the real
/// one, and the component suite's `SimulatedWait`, under `ManualClock`.
class UpdateWait
{
public:
    UpdateWait() = default;
    UpdateWait(const UpdateWait&) = delete;
    UpdateWait(UpdateWait&&) = delete;
    UpdateWait& operator=(const UpdateWait&) = delete;
    UpdateWait& operator=(UpdateWait&&) = delete;
    virtual ~UpdateWait() = default;

    /// The time to poll the client and the updater with.
    [[nodiscard]] virtual TimePoint now() = 0;

    /// Waits until \p deadline, or until there is something to deliver, then
    /// delivers it. `std::nullopt` means nobody has a deadline: the adapter
    /// still returns after a short while, so the run can check its own.
    virtual void wait_until(std::optional<TimePoint> deadline) = 0;

    /// Waits out a reconnect delay.
    virtual void sleep_for(Duration delay) = 0;
};

/// One attempt of a reconnect episode, as the open-a-link hook is told it.
struct ReconnectAttempt
{
    /// 1 for the first attempt of this episode.
    unsigned number = 0;
    /// The policy's bound: the last attempt has `number == max_attempts`.
    unsigned max_attempts = 0;
    /// The delay waited just before this attempt.
    Duration waited{};
};

/// The open-a-link hook's answer.
class LinkAttempt
{
public:
    /// A fresh link to rebind the client to. The application owns it, and it
    /// must outlive the client (the lifetime rules in docs/handoff.md).
    [[nodiscard]] static LinkAttempt opened(Transport& link)
    {
        return LinkAttempt{&link, false, std::nullopt};
    }

    /// Not yet: try again after the next delay, if the policy allows one.
    [[nodiscard]] static LinkAttempt retry()
    {
        return LinkAttempt{nullptr, false, std::nullopt};
    }

    /// Not yet, and why: if the policy runs out, this is what the updater is
    /// told (a port that is absent, say).
    [[nodiscard]] static LinkAttempt retry(Error why)
    {
        return LinkAttempt{nullptr, false, std::move(why)};
    }

    /// Stop the episode now, and tell the updater \p why (a port that exists
    /// and refuses will not change its mind).
    [[nodiscard]] static LinkAttempt give_up(Error why)
    {
        return LinkAttempt{nullptr, true, std::move(why)};
    }

    /// The link, when one was opened.
    [[nodiscard]] Transport* link() const noexcept
    {
        return link_;
    }

    [[nodiscard]] bool gives_up() const noexcept
    {
        return give_up_;
    }

    [[nodiscard]] const std::optional<Error>& error() const noexcept
    {
        return error_;
    }

private:
    // Not noexcept: an Error carries a reason string.
    LinkAttempt(Transport* link, bool give_up, std::optional<Error> error)
        : link_{link}, give_up_{give_up}, error_{std::move(error)}
    {}

    Transport* link_;
    bool give_up_;
    std::optional<Error> error_;
};

/// The approve hook's answer to `ConfirmationRequired`.
enum class Approval
{
    /// Confirm the new image: the update goes on to make it permanent.
    Confirm,
    /// Do not confirm, and end the run with the update still waiting: the
    /// device stays in its trial boot, which the next reset reverts
    /// (`--stop-before-confirm`). `run()` may be called again later.
    Stop,
};

/// What the application supplies. Every hook runs on the client context, in
/// `run()`, and never inside a library callback.
struct UpdateRunHooks
{
    /// Called once per reconnect attempt, after the policy's delay. It owns
    /// what it opens, may close the old link first, and may block. Empty means
    /// the application cannot reconnect: the episode gives up at once.
    std::function<LinkAttempt(const ReconnectAttempt&)> open_link;

    /// Called on `ConfirmationRequired`. Empty means `Approval::Confirm`.
    std::function<Approval()> approve;

    /// Every `UpdateEvent`, in order, for output only. Optional.
    std::function<void(const UpdateEvent&)> observe;
};

/// How patiently, and for how long.
struct UpdateRunSettings
{
    /// The reconnect patience: the application's decision. The default is no
    /// reconnect at all, so a run that is not told otherwise gives up at the
    /// first `ReconnectRequired` (ADR-0027).
    ReconnectSettings reconnect{};

    /// An end to the whole run, measured from each `run()` call. Without one,
    /// a run waits as long as the updater does.
    std::optional<Duration> overall_timeout;

    /// What the updater is told when the policy runs out and no attempt said
    /// why (`LinkAttempt::retry()` without an error).
    Error unreachable{ErrorCode::Disconnected, "could not reconnect"};
};

/// How a run ended.
enum class RunEnd
{
    /// The update finished; `UpdateRunOutcome::result` is the updater's own,
    /// or `ErrorCode::Internal` when the run had to cancel it (see
    /// `UpdateRun`).
    Finished,
    /// Nothing ran: `FirmwareUpdater::start()` refused the update, or there
    /// was no started update to carry on. `UpdateRunOutcome::result` says why,
    /// and nothing was sent.
    Refused,
    /// The approve hook answered `Approval::Stop`. The update is still
    /// running, in `AwaitingConfirmation`.
    StoppedBeforeConfirm,
    /// The overall deadline passed. The update is still running, and a
    /// reconnect it was waiting for is still owed: see `UpdateRun::run()`.
    TimedOut,
};

/// What `UpdateRun::run()` returns: how the run ended, and the updater's result
/// when it finished.
struct UpdateRunOutcome
{
    RunEnd end = RunEnd::Finished;
    /// For `Finished`, the result `UpdateFinished` carried; for `Refused`, the
    /// refusal. Otherwise an error naming the end: `InvalidState` for a stop,
    /// `Timeout` for the deadline.
    Result<UpdateReport> result;
    /// True if a reconnect episode of this run gave up and told the updater.
    bool gave_up_reconnecting = false;
};

/// Starts one update and runs it to its end. Not copyable or movable: the
/// hooks usually capture what is around it.
///
/// Holds the client, the updater and the wait adapter by reference; declare
/// them, and every link, before the run.
class UpdateRun
{
public:
    UpdateRun(SmpClient& client, FirmwareUpdater& updater, UpdateWait& wait,
              UpdateRunSettings settings, UpdateRunHooks hooks);

    UpdateRun(const UpdateRun&) = delete;
    UpdateRun(UpdateRun&&) = delete;
    UpdateRun& operator=(const UpdateRun&) = delete;
    UpdateRun& operator=(UpdateRun&&) = delete;
    ~UpdateRun() = default;

    /// Starts an update of \p source under \p plan -- one image, committed
    /// by smply, as `FirmwareUpdater::start(ImageSource&, ...)` -- and drives
    /// it until it finishes, the approve hook stops it, or the overall
    /// deadline passes. Blocks. A refused start is `RunEnd::Refused`.
    ///
    /// \p source is borrowed until the update ends, as by the updater.
    [[nodiscard]] UpdateRunOutcome run(ImageSource& source, const UpdatePlan& plan);

    /// \overload Starts an update of the image list \p targets.
    [[nodiscard]] UpdateRunOutcome run(std::span<const ImageTarget> targets,
                                       const UpdatePlan& plan);

    /// Carries on an update this run started, after a stop or a timeout left
    /// it running. Without one, `RunEnd::Refused` with `InvalidState`.
    ///
    /// A timeout during a reconnect episode leaves the reconnect owed: this
    /// starts with it, as a **fresh** episode -- first attempt, first delay --
    /// under its own overall deadline, rather than continuing the old one's
    /// count. A reconnect delay that would reach the deadline is cut to the
    /// time left, so no link is opened after it.
    [[nodiscard]] UpdateRunOutcome run();

private:
    /// What one reconnect episode came to.
    enum class Episode
    {
        Rebound,
        GaveUp,
        TimedOut,
    };

    /// The handler the run starts the update with. It only queues the event;
    /// the run acts on it, and forwards it to `observe`, after the poll that
    /// raised it. It holds the queue by shared ownership, so an updater that
    /// outlives the run -- and completes the update in its destructor -- does
    /// not reach a dangling run.
    [[nodiscard]] UpdateEventCallback event_handler() const;

    /// Runs the update `start` began, or reports its refusal.
    [[nodiscard]] UpdateRunOutcome started(Result<void> start);

    /// The updater refused \p call, which it does only outside the state the
    /// run saw it in. Cancels the update, so it ends, and records why.
    void refused(const char* call);

    /// Delivers queued events to `observe`, noting the ones the run acts on.
    void deliver();
    [[nodiscard]] Episode reconnect(std::optional<TimePoint> deadline);
    [[nodiscard]] std::optional<TimePoint> next_wake(std::optional<TimePoint> deadline) const;

    SmpClient& client_;
    FirmwareUpdater& updater_;
    UpdateWait& wait_;
    UpdateRunSettings settings_;
    UpdateRunHooks hooks_;
    ReconnectPolicy policy_;
    std::shared_ptr<std::deque<UpdateEvent>> inbox_;

    /// An update this run started has not finished.
    bool running_ = false;
    bool reconnect_pending_ = false;
    bool confirm_pending_ = false;
    std::optional<Result<UpdateReport>> finished_;
    /// Set when the run cancelled the update over a refused call: what the
    /// run then reports instead of the cancellation.
    std::optional<Error> internal_;
};

} // namespace smply

#endif // SMPLY_RUN_UPDATE_RUN_HPP
