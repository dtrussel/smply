// SPDX-License-Identifier: Apache-2.0
#ifndef SMPLY_TRANSPORTS_SERIAL_PORT_SERIAL_LINK_CORE_HPP
#define SMPLY_TRANSPORTS_SERIAL_PORT_SERIAL_LINK_CORE_HPP

/// \file
/// The half of `SerialPortTransport` that is the same on every platform: its
/// one `State`, every member function, the order `close()` runs in, how the
/// I/O thread's work reaches the client context, and what the link counts.
///
/// A platform supplies four functions (`platform::open`, `run`, `wake` and
/// `release`) and a `PlatformPort` holding its handles; nothing else. Exactly
/// one platform is compiled into a build, so the seam between this file and a
/// platform is a link-time one: no virtual calls and no template.
///
/// The POSIX half runs in CI against a pseudo-terminal and the Win32 half is
/// compile-only there (ADR-0020). Everything in this file is therefore tested
/// for both by `tests/serial_port/`, which is why a rule that does not depend
/// on the operating system belongs here and not in a platform file.

#include "serial_port/serial_link.hpp"
#include "serial_port/serial_port_config.hpp"
#include "serial_port/serial_port_transport.hpp"

#include "common/link_state.hpp"
#include "common/send_queue.hpp"

#include "smply/bytes.hpp"
#include "smply/error.hpp"
#include "smply/result.hpp"
#include "smply/transport.hpp"
#include "smply/util/dispatcher.hpp"

#if defined(_WIN32)
#include "serial_port/win32/platform_port.hpp"
#else
#include "serial_port/posix/platform_port.hpp"
#endif

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace smply::transport {

/// Everything the adapter owns, split by which thread may touch what.
struct SerialPortTransport::State
{
    // --- client context only, no synchronisation needed ---------------------

    TransportListener* listener = nullptr;
    LinkState link;
    std::size_t max_message = 0;

    // --- set once by open(), read-only afterwards ----------------------------

    /// Owned by the application; carries closures to the client context.
    Dispatcher* inbound = nullptr;

    /// The platform's handles, opened by `platform::open()` and released by
    /// `platform::release()`. Which of its fields which thread may touch is
    /// documented with each platform's definition.
    PlatformPort port;

    // --- shared between the client context and the I/O thread ---------------

    /// Cleared the moment the link stops accepting work -- by `close()`, or
    /// when the I/O thread exits. Read by `send()` so a message offered after
    /// the port has gone is refused rather than queued for a thread that has
    /// exited.
    std::atomic<bool> accepting{true};
    /// Asks the I/O thread to exit.
    std::atomic<bool> stop{false};

    /// Guards `outbound` and `stats`. Never held across a system call that can
    /// block, and never held by the client context while it joins the thread.
    mutable std::mutex mutex;
    SendQueue outbound;
    SerialLinkCounters stats;

    std::thread io;

    // --- the I/O thread only --------------------------------------------------

    SerialInbound rx;
    /// The framed message being written, and how much of it has gone.
    std::vector<std::byte> writing;
    std::size_t written = 0;
};

/// What the core offers a platform's I/O thread. Each is called on the I/O
/// thread only.
namespace link_core {

/// Feeds bytes read from the port to the deframer, counts them, and posts
/// every completed packet to the client context -- in that order, so a packet
/// the listener has seen is always one `counters()` already shows.
void deliver_read(const std::shared_ptr<SerialPortTransport::State>& state, ConstBytes bytes);

/// Records that \p count more bytes of the current message were written, and
/// finishes the message when the last of it has gone.
void account_written(SerialPortTransport::State& state, std::size_t count);

/// Takes the next framed message for the writer, if there is one. Releases the
/// writer's claim when there is none (`SendQueue::next_for_writer()`).
void take_next(SerialPortTransport::State& state);

/// Queues the end of the link for the client context. It closes the link
/// before telling the listener, so "no callback after `on_disconnected()`"
/// (smply/transport.hpp) holds by construction.
///
/// Every failure this adapter sees ends the link: a port that cannot be read or
/// written will not start working on the next `poll()`, and a message abandoned
/// part-way cannot be resumed. So there is no `on_transport_error()` path.
void post_lost(const std::shared_ptr<SerialPortTransport::State>& state, const Error& error);

} // namespace link_core

/// What a platform supplies. Defined once per platform, in
/// `posix/serial_port_posix.cpp` or `win32/serial_port_win32.cpp`.
namespace platform {

/// Opens the port and whatever wakes the I/O thread, and configures the port:
/// 8N1 at `config.baud`, the requested flow control, and nothing left over
/// from before the open. On failure, `release()` closes whatever was opened.
[[nodiscard]] Result<void> open(PlatformPort& port, const SerialPortConfig& config);

/// The I/O thread's body. Returns on `State::stop`, or after reporting through
/// `link_core::post_lost()` that the port failed. Once it returns, the core
/// stops accepting messages.
void run(const std::shared_ptr<SerialPortTransport::State>& state);

/// Wakes the I/O thread: a message is waiting, or stop. Called on the client
/// context, and with a port that `open()` never finished opening.
void wake(const PlatformPort& port) noexcept;

/// Closes every handle. Called on the client context, once the I/O thread has
/// been joined, or after a failed `open()`. Idempotent.
void release(PlatformPort& port) noexcept;

} // namespace platform

} // namespace smply::transport

#endif // SMPLY_TRANSPORTS_SERIAL_PORT_SERIAL_LINK_CORE_HPP
