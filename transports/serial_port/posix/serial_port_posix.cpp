// SPDX-License-Identifier: Apache-2.0

/// \file
/// The POSIX platform of `SerialPortTransport`: `termios` to configure the
/// port, one I/O thread running `poll()` over the port and a wake-up pipe.
///
/// Only what needs the operating system is here. The transport itself, the
/// order `close()` runs in, and what the link counts are in
/// `serial_link_core.cpp`, shared with `win32/serial_port_win32.cpp`.

#include "serial_port/posix/platform_port.hpp"
#include "serial_port/posix/posix_detail.hpp"
#include "serial_port/serial_link_core.hpp"
#include "serial_port/serial_port_config.hpp"
#include "serial_port/serial_port_transport.hpp"

#include "smply/bytes.hpp"
#include "smply/error.hpp"
#include "smply/result.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <termios.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <memory>
#include <optional>
#include <system_error>

namespace smply::transport {

namespace {

using State = SerialPortTransport::State;

/// Closes a descriptor that may already be closed. `close()` failing leaves
/// nothing to recover: the descriptor is released either way on Linux and
/// macOS, and retrying risks closing one another thread has just opened.
void close_fd(int& fd) noexcept
{
    if (fd >= 0) {
        static_cast<void>(::close(fd));
        fd = -1;
    }
}

/// True for the errno of a non-blocking call that would have blocked. POSIX
/// allows `EAGAIN` and `EWOULDBLOCK` to differ; Linux and macOS make them
/// equal, and comparing against both there is a GCC `-Wlogical-op` error.
[[nodiscard]] constexpr bool would_block(int error_number) noexcept
{
#if EAGAIN == EWOULDBLOCK
    return error_number == EAGAIN;
#else
    return error_number == EAGAIN || error_number == EWOULDBLOCK;
#endif
}

/// Everything read so far, handed to the core. \return false when the port
/// has failed and the thread should stop.
[[nodiscard]] bool read_port(const std::shared_ptr<State>& state)
{
    std::array<std::byte, 512> buffer{};
    for (;;) {
        const ssize_t got = ::read(state->port.fd, buffer.data(), buffer.size());
        if (got > 0) {
            link_core::deliver_read(state,
                                    ConstBytes{buffer.data(), static_cast<std::size_t>(got)});
            continue;
        }
        if (got == 0) {
            // End of file on a tty: the other end hung up.
            link_core::post_lost(state,
                                 Error{ErrorCode::Disconnected, "serial_port: the port hung up"});
            return false;
        }
        const int error_number = errno;
        if (would_block(error_number)) {
            return true;
        }
        if (error_number == EINTR) {
            continue;
        }
        // EIO is what a vanished USB port and a closed pseudo-terminal master
        // both answer, and it maps to Disconnected; anything else is reported
        // as a transport error, but still ends the link -- a port that cannot
        // be read will not start working on the next poll.
        link_core::post_lost(state,
                             posix::error_from_errno(error_number, "serial_port: a read failed"));
        return false;
    }
}

/// Writes as much of the current message as the port takes. \return false when
/// the port has failed and the thread should stop.
[[nodiscard]] bool write_port(const std::shared_ptr<State>& state)
{
    while (!state->writing.empty()) {
        const std::size_t left = state->writing.size() - state->written;
        const ssize_t put = ::write(state->port.fd, state->writing.data() + state->written, left);
        if (put > 0) {
            link_core::account_written(*state, static_cast<std::size_t>(put));
            continue;
        }
        const int error_number = errno;
        if (put < 0 && would_block(error_number)) {
            return true; // the port's buffer is full; poll() says when it drains
        }
        if (put < 0 && error_number == EINTR) {
            continue;
        }
        // A message abandoned part-way leaves the device holding a partial
        // packet; the next message's first frame carries a fresh start marker,
        // which makes the device discard it (protocol-notes section 8). So a
        // write failure ends the link rather than carrying on and hoping.
        link_core::post_lost(state,
                             posix::error_from_errno(error_number, "serial_port: a write failed"));
        return false;
    }
    return true;
}

/// Drains the wake-up pipe, so the next `poll()` sleeps again.
void drain_wake(const PlatformPort& port) noexcept
{
    std::array<std::byte, 64> sink{};
    while (::read(port.wake_read, sink.data(), sink.size()) > 0) {
    }
}

/// Opens the wake-up pipe, non-blocking at both ends.
[[nodiscard]] Result<void> open_wake_pipe(PlatformPort& port)
{
    std::array<int, 2> ends{-1, -1};
    if (::pipe(ends.data()) != 0) {
        return fail(ErrorCode::TransportError, "serial_port: cannot create the wake-up pipe");
    }
    port.wake_read = ends[0];
    port.wake_write = ends[1];
    for (const int end : ends) {
        if (::fcntl(end, F_SETFL, O_NONBLOCK) != 0 || ::fcntl(end, F_SETFD, FD_CLOEXEC) != 0) {
            return fail(ErrorCode::TransportError, "serial_port: cannot configure the pipe");
        }
    }
    return {};
}

/// Opens and configures the port: 8N1, raw, non-blocking, flushed.
[[nodiscard]] Result<void> open_port(PlatformPort& port, const SerialPortConfig& config)
{
    const std::optional<speed_t> speed = posix::speed_for_baud(config.baud);
    if (!speed.has_value()) {
        return fail(ErrorCode::InvalidArgument, "serial_port: this platform cannot set that rate");
    }

    port.fd = ::open(config.path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (port.fd < 0) {
        return fail(posix::error_from_errno(errno, "serial_port: cannot open the port"));
    }

    termios settings{};
    if (::tcgetattr(port.fd, &settings) != 0) {
        return fail(posix::error_from_errno(errno, "serial_port: not a serial port"));
    }
    ::cfmakeraw(&settings);
    settings.c_cflag &= ~static_cast<tcflag_t>(CSIZE | PARENB | CSTOPB);
    settings.c_cflag |= static_cast<tcflag_t>(CS8 | CLOCAL | CREAD);
#ifdef CRTSCTS
    // Through a constant rather than a cast: CRTSCTS is already unsigned on
    // Linux, where GCC calls the cast useless, and a plain int elsewhere.
    constexpr tcflag_t kRtsCts = CRTSCTS;
    settings.c_cflag &= ~kRtsCts;
    if (config.flow == FlowControl::RtsCts) {
        settings.c_cflag |= kRtsCts;
    }
#else
    if (config.flow == FlowControl::RtsCts) {
        return fail(ErrorCode::InvalidArgument, "serial_port: no RTS/CTS on this platform");
    }
#endif
    // VMIN 1, not 0. With VMIN and VTIME both 0, Linux answers a read of an
    // empty tty with 0 even under O_NONBLOCK, which is indistinguishable from
    // end of file: the first version of this adapter reported a hang-up
    // after every read. With VMIN 1 an empty non-blocking read is EAGAIN, and
    // 0 means what it says. poll() does the waiting either way.
    settings.c_cc[VMIN] = 1;
    settings.c_cc[VTIME] = 0;
    if (::cfsetispeed(&settings, *speed) != 0 || ::cfsetospeed(&settings, *speed) != 0) {
        return fail(ErrorCode::InvalidArgument, "serial_port: this platform cannot set that rate");
    }
    if (::tcsetattr(port.fd, TCSANOW, &settings) != 0) {
        return fail(posix::error_from_errno(errno, "serial_port: cannot configure the port"));
    }
    // Only one process may usefully hold a console (handoff.md, the bench).
    // Best effort: a pseudo-terminal or an old driver may not support it, and
    // failing the open for that would refuse a working port.
    static_cast<void>(::ioctl(port.fd, TIOCEXCL));
    // Bytes left over from before this open -- boot output, half a frame --
    // must not be read as the start of the first response.
    static_cast<void>(::tcflush(port.fd, TCIOFLUSH));
    return {};
}

} // namespace

// --- platform: what the core calls -------------------------------------------

Result<void> platform::open(PlatformPort& port, const SerialPortConfig& config)
{
    if (Result<void> opened = open_wake_pipe(port); !opened.has_value()) {
        return opened;
    }
    return open_port(port, config);
}

void platform::run(const std::shared_ptr<State>& state)
{
    for (;;) {
        if (state->stop.load(std::memory_order_acquire)) {
            return;
        }
        if (state->writing.empty()) {
            link_core::take_next(*state);
        }

        std::array<pollfd, 2> fds{};
        fds[0].fd = state->port.fd;
        fds[0].events = static_cast<short>(state->writing.empty() ? POLLIN : (POLLIN | POLLOUT));
        fds[1].fd = state->port.wake_read;
        fds[1].events = POLLIN;

        if (::poll(fds.data(), fds.size(), -1) < 0) {
            const int error_number = errno;
            if (error_number == EINTR) {
                continue;
            }
            link_core::post_lost(
                state, Error{ErrorCode::TransportError, "serial_port: poll failed"}.with_os_error(
                           {error_number, std::generic_category()}));
            return;
        }

        if ((fds[1].revents & POLLIN) != 0) {
            drain_wake(state->port);
        }
        const short revents = fds[0].revents;
        if ((revents & POLLIN) != 0 && !read_port(state)) {
            return;
        }
        if ((revents & POLLOUT) != 0 && !write_port(state)) {
            return;
        }
        if ((revents & POLLIN) == 0 && (revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
            // Hung up with nothing left to read. With POLLIN also set, the
            // read above has already reported it, from the read's own errno.
            link_core::post_lost(state,
                                 Error{ErrorCode::Disconnected, "serial_port: the port hung up"});
            return;
        }
    }
}

/// Nudges the I/O thread out of `poll()`. A full pipe already holds a wake-up,
/// so `EAGAIN` is success.
void platform::wake(const PlatformPort& port) noexcept
{
    if (port.wake_write < 0) {
        return;
    }
    const std::byte token{1};
    // Bound to a name rather than cast to void: glibc marks write() as
    // warn_unused_result under _FORTIFY_SOURCE, which a Release build turns
    // on, and GCC does not accept a void cast as using the result.
    const ssize_t ignored = ::write(port.wake_write, &token, 1);
    static_cast<void>(ignored);
}

void platform::release(PlatformPort& port) noexcept
{
    // Give up exclusive use before letting go of the port. TIOCEXCL belongs to
    // the tty, not to this descriptor, and outlives it for as long as anything
    // else still holds the port open -- so without this, reopening after a
    // reset is refused with EBUSY for every user but root, which is exactly
    // how CI found it when a root container had not.
    if (port.fd >= 0) {
        static_cast<void>(::ioctl(port.fd, TIOCNXCL));
    }
    close_fd(port.fd);
    close_fd(port.wake_read);
    close_fd(port.wake_write);
}

} // namespace smply::transport
