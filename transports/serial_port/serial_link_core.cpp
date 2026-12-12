// SPDX-License-Identifier: Apache-2.0

/// \file
/// `SerialPortTransport` on every platform; see `serial_link_core.hpp`.

#include "serial_port/serial_link_core.hpp"

#include "serial_port/serial_link.hpp"
#include "serial_port/serial_port_config.hpp"
#include "serial_port/serial_port_transport.hpp"

#include "common/link_state.hpp"
#include "common/send_queue.hpp"

#include "serial/serial_framing.hpp"

#include "smply/bytes.hpp"
#include "smply/error.hpp"
#include "smply/result.hpp"
#include "smply/transport.hpp"
#include "smply/util/dispatcher.hpp"

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace smply::transport {

namespace {

using State = SerialPortTransport::State;

/// Stops the thread, joins it, and closes the port. Client context; idempotent.
///
/// The order is the contract (design.md section 13): nothing may be delivered
/// once this begins, so `begin_close()` comes first and disarms every closure
/// already queued. It never drains or clears the `Dispatcher`, which belongs to
/// the application (handoff.md, "The Dispatcher belongs to the application").
void shutdown(State& state) noexcept
{
    if (!state.link.begin_close()) {
        return;
    }
    state.accepting.store(false, std::memory_order_release);
    state.stop.store(true, std::memory_order_release);
    platform::wake(state.port);
    if (state.io.joinable()) {
        state.io.join();
    }
    {
        const std::lock_guard<std::mutex> lock{state.mutex};
        state.outbound.discard_queued();
    }
    platform::release(state.port);
    state.listener = nullptr;
    state.link.finish_close();
}

/// Queues one inbound packet for the client context. It arrives already
/// copied out of the deframer, whose own view dies at its next line (the
/// borrowed-buffer rule), and the closure takes ownership of that copy.
void post_packet(const std::shared_ptr<State>& state, std::vector<std::byte> packet)
{
    state->inbound->post([state, owned = std::move(packet)] {
        if (!state->link.may_deliver() || state->listener == nullptr) {
            return;
        }
        state->listener->on_bytes(ConstBytes{owned});
    });
}

} // namespace

// --- link_core: what a platform's I/O thread calls ---------------------------

void link_core::deliver_read(const std::shared_ptr<State>& state, ConstBytes bytes)
{
    std::vector<std::vector<std::byte>> packets;
    state->rx.feed(bytes, [&packets](ConstBytes packet) {
        packets.emplace_back(packet.begin(), packet.end());
    });
    {
        const std::lock_guard<std::mutex> lock{state->mutex};
        state->stats.bytes_read += bytes.size();
        state->stats.deframe = state->rx.deframe_counters();
        state->stats.dropped_lines = state->rx.dropped_lines();
    }
    for (std::vector<std::byte>& packet : packets) {
        post_packet(state, std::move(packet));
    }
}

void link_core::account_written(State& state, std::size_t count)
{
    state.written += count;
    {
        const std::lock_guard<std::mutex> lock{state.mutex};
        state.stats.bytes_written += count;
    }
    if (state.written >= state.writing.size()) {
        state.writing.clear();
        state.written = 0;
    }
}

void link_core::take_next(State& state)
{
    const std::lock_guard<std::mutex> lock{state.mutex};
    std::optional<std::vector<std::byte>> next = state.outbound.next_for_writer();
    if (next.has_value()) {
        state.writing = std::move(*next);
        state.written = 0;
    }
}

void link_core::post_lost(const std::shared_ptr<State>& state, const Error& error)
{
    state->inbound->post([state, error] {
        if (!state->link.may_deliver()) {
            return;
        }
        TransportListener* listener = state->listener;
        shutdown(*state);
        if (listener != nullptr) {
            listener->on_disconnected(error);
        }
    });
}

// --- SerialPortTransport -----------------------------------------------------

SerialPortTransport::SerialPortTransport(std::shared_ptr<State> state) noexcept
    : state_{std::move(state)}
{}

SerialPortTransport::~SerialPortTransport()
{
    close();
}

Result<std::unique_ptr<SerialPortTransport>>
SerialPortTransport::open(const SerialPortConfig& config, Dispatcher& inbound)
{
    if (const Result<void> valid = validate(config); !valid.has_value()) {
        return fail(valid.error());
    }

    auto state = std::make_shared<State>();
    state->inbound = &inbound;
    state->max_message = config.max_message_size;

    if (const Result<void> opened = platform::open(state->port, config); !opened.has_value()) {
        // No thread yet, so this only closes what was opened.
        shutdown(*state);
        return fail(opened.error());
    }

    state->io = std::thread{[state] {
        platform::run(state);
        // Whatever made the thread stop, nothing more will be written.
        state->accepting.store(false, std::memory_order_release);
    }};
    return std::make_unique<SerialPortTransport>(std::move(state));
}

Result<void> SerialPortTransport::send(ConstBytes message)
{
    if (!state_->link.may_send() || !state_->accepting.load(std::memory_order_acquire)) {
        return fail(ErrorCode::Disconnected, "serial_port: the link is closed");
    }
    if (message.empty()) {
        return fail(ErrorCode::InvalidArgument, "serial_port: an empty SMP message");
    }
    if (message.size() > state_->max_message) {
        return fail(ErrorCode::MessageTooLarge, "serial_port: beyond the configured cap");
    }

    // Framed here, on the client context, and before the queue is offered
    // anything: the message is borrowed for this call only, and framing it is
    // the copy smply/transport.hpp asks a deferring transport to make.
    std::vector<std::byte> framed = frame_message(message);

    Admission admission = Admission::Busy;
    {
        const std::lock_guard<std::mutex> lock{state_->mutex};
        admission = state_->outbound.offer(std::move(framed));
    }
    switch (admission) {
    case Admission::Busy:
        return fail(ErrorCode::TransportBusy, "serial_port: two messages are already outbound");
    case Admission::StartWriter:
        platform::wake(state_->port);
        return {};
    case Admission::Queued:
        return {};
    }
    return {}; // LCOV_EXCL_LINE -- every enumerator is handled above
}

std::size_t SerialPortTransport::max_message_size() const noexcept
{
    return state_->max_message;
}

void SerialPortTransport::set_listener(TransportListener* listener) noexcept
{
    state_->listener = listener;
}

void SerialPortTransport::close() noexcept
{
    shutdown(*state_);
}

SerialLinkCounters SerialPortTransport::counters() const
{
    const std::lock_guard<std::mutex> lock{state_->mutex};
    SerialLinkCounters out = state_->stats;
    out.send = state_->outbound.counters();
    return out;
}

} // namespace smply::transport
