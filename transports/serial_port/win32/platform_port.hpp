// SPDX-License-Identifier: Apache-2.0
#ifndef SMPLY_TRANSPORTS_SERIAL_PORT_WIN32_PLATFORM_PORT_HPP
#define SMPLY_TRANSPORTS_SERIAL_PORT_WIN32_PLATFORM_PORT_HPP

/// \file
/// The Win32 handles of a serial link (`serial_link_core.hpp`).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstddef>

namespace smply::transport {

struct PlatformPort
{
    // --- set once by platform::open(), read-only until platform::release() --

    HANDLE port = INVALID_HANDLE_VALUE;
    /// Auto-reset: wakes the I/O thread for a waiting message, or for stop.
    HANDLE wake = nullptr;
    /// Manual-reset, one per overlapped direction.
    HANDLE read_done = nullptr;
    HANDLE write_done = nullptr;

    // --- the I/O thread only --------------------------------------------------

    /// Overlapped buffers must outlive the operation, so they live here rather
    /// than on the thread's stack.
    std::array<std::byte, 512> read_buffer{};
    OVERLAPPED read_op{};
    OVERLAPPED write_op{};
    bool read_pending = false;
    bool write_pending = false;
};

} // namespace smply::transport

#endif // SMPLY_TRANSPORTS_SERIAL_PORT_WIN32_PLATFORM_PORT_HPP
