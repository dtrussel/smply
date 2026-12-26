// SPDX-License-Identifier: Apache-2.0
#ifndef SMPLY_DFU_APP_BENCH_RECONNECT_HPP
#define SMPLY_DFU_APP_BENCH_RECONNECT_HPP

/// \file
/// The reconnect numbers the examples use, and the measurements behind them.
///
/// `smply::ReconnectSettings` ships no defaults (ADR-0027): a policy is the
/// application's decision, and a version promise should not freeze one bench's
/// numbers (ADR-0016). These are this repository's application's numbers.
/// Support code, not installed.
///
/// ### What they are for, measured on hardware
///
/// **This is a give-up bound, not a pacing schedule.** The values were chosen
/// without a radio, and the bench measured what they do on Windows: nothing.
/// `WinRtBleTransport::connect()` blocks inside the projection until the device
/// answers, so attempt 1 succeeded in every run and the doubling never ran; and
/// the bounded discovery retry now absorbs the platform's stale GATT cache
/// *inside* one attempt as well (design.md section 10).
///
/// The measurements, on a NUCLEO-WB55RG over a shared Intel radio
/// (`tests/hil/tools/measure_reset.py`, 20 plain resets, 16 complete rows):
///
///     the device advertises again      median 1.23 s   worst 1.79 s
///     the central reports the link gone  median 9.83 s
///     a GATT connection succeeds again   median 10.3 s
///
/// The middle row is the point. A reset is silent on the link, so the central
/// learns of it by supervision timeout (protocol-notes section 9, A20) -- by
/// which time the device has been advertising for eight seconds. A retry
/// schedule cannot pace a reconnect whose start it does not control, and no
/// delay chosen here would make the device return sooner. A swap reset
/// measures about 6.3 s to a usable link, still inside one attempt.
///
/// So `max_attempts` multiplied by `max_delay` is the **ceiling on how long the
/// tools wait for a device that is never coming back** -- roughly 40 s here.
/// The delays matter only on a transport whose connect fails fast, which is
/// every transport except WinRT's; they are kept honest by
/// `cli_dfu --flaky-reconnect` on every push. Shortening `first_delay` to
/// "reconnect sooner" on WinRT would change nothing at all.

#include "smply/run/reconnect_policy.hpp"

#include <chrono>

namespace smply::dfu_app {

/// 500 ms doubling to 8 s, six attempts: about 40 s before giving up.
[[nodiscard]] constexpr ReconnectSettings bench_reconnect_settings() noexcept
{
    return ReconnectSettings{
        .first_delay = std::chrono::milliseconds{500},
        .max_delay = std::chrono::seconds{8},
        .max_attempts = 6,
    };
}

} // namespace smply::dfu_app

#endif // SMPLY_DFU_APP_BENCH_RECONNECT_HPP
