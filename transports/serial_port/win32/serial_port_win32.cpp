// SPDX-License-Identifier: Apache-2.0

/// \file
/// The Win32 platform of `SerialPortTransport`: `CreateFile` and a `DCB` to
/// configure the port, one I/O thread waiting on overlapped reads and writes
/// and a wake-up event.
///
/// Only what needs the operating system is here. The transport itself, the
/// order `close()` runs in, and what the link counts are in
/// `serial_link_core.cpp`, shared with `posix/serial_port_posix.cpp` and so
/// tested in CI through it. This file is compiled by the `windows-msvc` job
/// and has never opened a real port (ADR-0020). It is outside clang-tidy and
/// cppcheck, like `transports/winrt_ble/`, because neither can see a Windows
/// translation unit from the Linux build they run in; MSVC `/W4 /WX` stands
/// in for them.

#include "serial_port/serial_link_core.hpp"
#include "serial_port/serial_port_config.hpp"
#include "serial_port/serial_port_transport.hpp"
#include "serial_port/win32/platform_port.hpp"

#include "smply/bytes.hpp"
#include "smply/error.hpp"
#include "smply/result.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <string>
#include <system_error>

namespace smply::transport {

namespace {

using State = SerialPortTransport::State;

void close_handle(HANDLE& handle, HANDLE empty) noexcept
{
    if (handle != empty && handle != nullptr) {
        static_cast<void>(::CloseHandle(handle));
        handle = empty;
    }
}

/// A `GetLastError()` value as the OS diagnostic an `Error` carries (ADR-0026).
[[nodiscard]] std::error_code win32_error(DWORD code) noexcept
{
    return std::error_code{static_cast<int>(code), std::system_category()};
}

/// The error that ends the link once it is open, carrying \p code, the
/// `GetLastError()` of the call that failed.
[[nodiscard]] Error lost_error(DWORD code) noexcept
{
    return Error{ErrorCode::Disconnected, "serial_port: the port failed or went away"}
        .with_os_error(win32_error(code));
}

/// What a failed Win32 call means to a `Transport` caller while **opening**.
/// Once open, every failure ends the link and is reported as `Disconnected`,
/// because a vanished USB CDC port answers with several different codes
/// (`ERROR_ACCESS_DENIED`, `ERROR_GEN_FAILURE`, `ERROR_DEVICE_REMOVED`) and
/// none of them means the port will work again.
[[nodiscard]] Error open_error(DWORD code, const char* where) noexcept
{
    switch (code) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_DEVICE_REMOVED:
        return Error{ErrorCode::Disconnected, where}.with_os_error(win32_error(code));
    case ERROR_INVALID_NAME:
    case ERROR_INVALID_PARAMETER:
    case ERROR_NOT_SUPPORTED:
        return Error{ErrorCode::InvalidArgument, where}.with_os_error(win32_error(code));
    default:
        return Error{ErrorCode::TransportError, where}.with_os_error(win32_error(code));
    }
}

/// Issues the next overlapped read. \return false when the port has failed.
[[nodiscard]] bool start_read(PlatformPort& port) noexcept
{
    port.read_op = OVERLAPPED{};
    port.read_op.hEvent = port.read_done;
    if (::ReadFile(port.port, port.read_buffer.data(), static_cast<DWORD>(port.read_buffer.size()),
                   nullptr, &port.read_op) == 0 &&
        ::GetLastError() != ERROR_IO_PENDING) {
        return false;
    }
    // Completed or pending, the event is signalled when the result is ready,
    // so both are collected the same way.
    port.read_pending = true;
    return true;
}

/// Issues an overlapped write of what is left of the current message.
[[nodiscard]] bool start_write(State& state) noexcept
{
    PlatformPort& port = state.port;
    const std::size_t left = state.writing.size() - state.written;
    const auto chunk = static_cast<DWORD>(std::min<std::size_t>(left, 0x10000U));
    port.write_op = OVERLAPPED{};
    port.write_op.hEvent = port.write_done;
    if (::WriteFile(port.port, state.writing.data() + state.written, chunk, nullptr,
                    &port.write_op) == 0 &&
        ::GetLastError() != ERROR_IO_PENDING) {
        return false;
    }
    port.write_pending = true;
    return true;
}

/// Collects a finished read and hands what it read to the core.
[[nodiscard]] bool finish_read(const std::shared_ptr<State>& state)
{
    PlatformPort& port = state->port;
    DWORD got = 0;
    port.read_pending = false;
    if (::GetOverlappedResult(port.port, &port.read_op, &got, FALSE) == 0) {
        return false;
    }
    if (got > 0) {
        link_core::deliver_read(state,
                                ConstBytes{port.read_buffer.data(), static_cast<std::size_t>(got)});
    }
    // A zero-byte completion is the read timeout expiring with nothing to
    // read (see the COMMTIMEOUTS in open_port()), not an end of file.
    return true;
}

[[nodiscard]] bool finish_write(State& state)
{
    PlatformPort& port = state.port;
    DWORD put = 0;
    port.write_pending = false;
    if (::GetOverlappedResult(port.port, &port.write_op, &put, FALSE) == 0) {
        return false;
    }
    link_core::account_written(state, static_cast<std::size_t>(put));
    return true;
}

/// Cancels whatever is outstanding and waits for it, so no operation can
/// write into `State` after the thread has returned.
void cancel_pending(PlatformPort& port) noexcept
{
    if (!port.read_pending && !port.write_pending) {
        return;
    }
    static_cast<void>(::CancelIoEx(port.port, nullptr));
    DWORD ignored = 0;
    if (port.read_pending) {
        static_cast<void>(::GetOverlappedResult(port.port, &port.read_op, &ignored, TRUE));
        port.read_pending = false;
    }
    if (port.write_pending) {
        static_cast<void>(::GetOverlappedResult(port.port, &port.write_op, &ignored, TRUE));
        port.write_pending = false;
    }
}

/// The I/O loop. Returns on `stop`, or after reporting that the port failed.
void serve(const std::shared_ptr<State>& state)
{
    PlatformPort& port = state->port;
    // Each failure below reads GetLastError() straight after the call that
    // failed returned false, before anything else can overwrite it.
    if (!start_read(port)) {
        link_core::post_lost(state, lost_error(::GetLastError()));
        return;
    }
    for (;;) {
        if (state->stop.load(std::memory_order_acquire)) {
            return;
        }
        if (state->writing.empty()) {
            link_core::take_next(*state);
        }
        if (!state->writing.empty() && !port.write_pending && !start_write(*state)) {
            link_core::post_lost(state, lost_error(::GetLastError()));
            return;
        }

        std::array<HANDLE, 3> handles{port.wake, port.read_done, port.write_done};
        const DWORD count = port.write_pending ? 3U : 2U;
        const DWORD woke = ::WaitForMultipleObjects(count, handles.data(), FALSE, INFINITE);
        if (woke == WAIT_FAILED) {
            link_core::post_lost(
                state, Error{ErrorCode::TransportError, "serial_port: wait failed"}.with_os_error(
                           win32_error(::GetLastError())));
            return;
        }

        // Check each direction rather than trusting the index: several may be
        // ready at once, and WaitForMultipleObjects reports only the first.
        if (port.read_pending && ::WaitForSingleObject(port.read_done, 0) == WAIT_OBJECT_0) {
            if (!finish_read(state) || !start_read(port)) {
                link_core::post_lost(state, lost_error(::GetLastError()));
                return;
            }
        }
        if (port.write_pending && ::WaitForSingleObject(port.write_done, 0) == WAIT_OBJECT_0) {
            if (!finish_write(*state)) {
                link_core::post_lost(state, lost_error(::GetLastError()));
                return;
            }
        }
    }
}

[[nodiscard]] Result<void> open_events(PlatformPort& port)
{
    port.wake = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    port.read_done = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    port.write_done = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (port.wake == nullptr || port.read_done == nullptr || port.write_done == nullptr) {
        return fail(Error{ErrorCode::TransportError, "serial_port: cannot create the I/O events"}
                        .with_os_error(win32_error(::GetLastError())));
    }
    return {};
}

/// `COM4` becomes `\\.\COM4`, which is the only spelling that works for
/// `COM10` and above. A path already in that form is used as it is.
[[nodiscard]] std::wstring device_name(const std::string& path)
{
    std::wstring name;
    if (path.rfind("\\\\.\\", 0) != 0) {
        name = L"\\\\.\\";
    }
    for (const char c : path) {
        name.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    }
    return name;
}

/// Opens and configures the port: 8N1, binary, no software flow control,
/// timeouts that make an overlapped read return as soon as any byte arrives.
[[nodiscard]] Result<void> open_port(PlatformPort& port, const SerialPortConfig& config)
{
    port.port = ::CreateFileW(device_name(config.path).c_str(), GENERIC_READ | GENERIC_WRITE,
                              0, // exclusive: only one process may hold a console
                              nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (port.port == INVALID_HANDLE_VALUE) {
        return fail(open_error(::GetLastError(), "serial_port: cannot open the port"));
    }

    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (::GetCommState(port.port, &dcb) == 0) {
        return fail(open_error(::GetLastError(), "serial_port: not a serial port"));
    }
    dcb.BaudRate = config.baud;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    // Constants assigned in branches, not a conditional expression: these are
    // one- and two-bit fields, and a computed value narrowed into one is the
    // kind of conversion /W4 reports.
    if (config.flow == FlowControl::RtsCts) {
        dcb.fOutxCtsFlow = TRUE;
        dcb.fRtsControl = RTS_CONTROL_HANDSHAKE;
    } else {
        dcb.fOutxCtsFlow = FALSE;
        dcb.fRtsControl = RTS_CONTROL_ENABLE;
    }
    dcb.fOutxDsrFlow = FALSE;
    // DTR asserted, as a POSIX open does: some USB CDC ACM firmware waits for
    // it before sending anything.
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    dcb.fNull = FALSE;
    dcb.fAbortOnError = FALSE;
    if (::SetCommState(port.port, &dcb) == 0) {
        return fail(open_error(::GetLastError(), "serial_port: cannot configure the port"));
    }

    // MAXDWORD / MAXDWORD / a constant is the documented combination for "return
    // as soon as anything has arrived, or after the constant with nothing".
    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = 1000;
    if (::SetCommTimeouts(port.port, &timeouts) == 0) {
        return fail(open_error(::GetLastError(), "serial_port: cannot set the port's timeouts"));
    }
    static_cast<void>(
        ::PurgeComm(port.port, PURGE_RXCLEAR | PURGE_TXCLEAR | PURGE_RXABORT | PURGE_TXABORT));
    return {};
}

} // namespace

// --- platform: what the core calls -------------------------------------------

Result<void> platform::open(PlatformPort& port, const SerialPortConfig& config)
{
    if (Result<void> opened = open_events(port); !opened.has_value()) {
        return opened;
    }
    return open_port(port, config);
}

void platform::run(const std::shared_ptr<State>& state)
{
    serve(state);
    // Whatever ended the loop, no overlapped operation may outlive the thread.
    cancel_pending(state->port);
}

void platform::wake(const PlatformPort& port) noexcept
{
    if (port.wake != nullptr) {
        static_cast<void>(::SetEvent(port.wake));
    }
}

void platform::release(PlatformPort& port) noexcept
{
    close_handle(port.port, INVALID_HANDLE_VALUE);
    close_handle(port.wake, nullptr);
    close_handle(port.read_done, nullptr);
    close_handle(port.write_done, nullptr);
}

} // namespace smply::transport
