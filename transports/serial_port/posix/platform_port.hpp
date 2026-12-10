// SPDX-License-Identifier: Apache-2.0
#ifndef SMPLY_TRANSPORTS_SERIAL_PORT_POSIX_PLATFORM_PORT_HPP
#define SMPLY_TRANSPORTS_SERIAL_PORT_POSIX_PLATFORM_PORT_HPP

/// \file
/// The POSIX handles of a serial link (`serial_link_core.hpp`).

namespace smply::transport {

/// Set once by `platform::open()` and read-only until `platform::release()`,
/// which runs only once the I/O thread has been joined.
struct PlatformPort
{
    int fd = -1;
    /// The self-pipe that wakes the I/O thread's `poll()`: a message is
    /// waiting, or stop.
    int wake_read = -1;
    int wake_write = -1;
};

} // namespace smply::transport

#endif // SMPLY_TRANSPORTS_SERIAL_PORT_POSIX_PLATFORM_PORT_HPP
