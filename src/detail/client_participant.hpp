// SPDX-License-Identifier: Apache-2.0
#ifndef SMPLY_DETAIL_CLIENT_PARTICIPANT_HPP
#define SMPLY_DETAIL_CLIENT_PARTICIPANT_HPP

/// \file
/// The one pump (ADR-0027): how a layer above `SmpClient` keeps deadlines of
/// its own without the application pumping a second object.
///
/// A participant attaches to its client. From then on `SmpClient::poll(now)`
/// calls the participant's `on_poll(now)` after its own work, and
/// `SmpClient::next_deadline()` includes the participant's deadline. That is
/// the order every application wrote before, when it called the client's
/// `poll()` and then the updater's with the same `now`, so attaching changes
/// no timing.
///
/// Internal on purpose. `FirmwareUpdater` is the only participant, and nothing
/// in the public headers names this interface: the public header declares
/// `ClientAccess` a friend of `SmpClient` and nothing more.

#include "smply/clock.hpp"

#include <optional>

namespace smply {
class SmpClient;
} // namespace smply

namespace smply::detail {

/// Something with deadlines that `SmpClient::poll()` drives.
class ClientParticipant
{
public:
    /// Called from `SmpClient::poll(now)`, after the client's own deadlines and
    /// deferred work, on the client context.
    virtual void on_poll(TimePoint now) = 0;

    /// The earliest point at which `on_poll()` has something to do, or
    /// `std::nullopt`.
    [[nodiscard]] virtual std::optional<TimePoint> participant_deadline() const noexcept = 0;

protected:
    ClientParticipant() = default;
    ClientParticipant(const ClientParticipant&) = default;
    ClientParticipant(ClientParticipant&&) = default;
    ClientParticipant& operator=(const ClientParticipant&) = default;
    ClientParticipant& operator=(ClientParticipant&&) = default;
    /// Not virtual: a participant is never owned or destroyed through this
    /// interface.
    ~ClientParticipant() = default;
};

/// The client's side of attaching, reachable only from inside the library.
class ClientAccess
{
public:
    /// Adds \p participant to \p client's poll. Attaching twice is a no-op.
    static void attach(SmpClient& client, ClientParticipant& participant);

    /// Removes \p participant. A participant must detach before it is destroyed;
    /// the client must still exist when it does, which the lifetime rules
    /// already require (the participant holds a reference to it).
    static void detach(SmpClient& client, ClientParticipant& participant) noexcept;
};

} // namespace smply::detail

#endif // SMPLY_DETAIL_CLIENT_PARTICIPANT_HPP
