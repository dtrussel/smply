# ADR-0027 — One pump, and the update run installed as `smply::run`

**Status:** Accepted (2026-12-26). Amends [ADR-0003](ADR-0003-async-model.md):
the application pumps `SmpClient` alone, and `FirmwareUpdater` has no
`poll()` or `next_deadline()` of its own. Amends
[ADR-0016](ADR-0016-installed-package-and-versioning.md): the installed
package gains `smply::run`. Both ADRs' other decisions stand.

## Context

The roadmap's "Road to 1.0" asked for the public surface to be frozen, and named
two open questions as the last things standing in the way.

**Two clocks.** ADR-0003 has the application drive time into the core: it calls
`SmpClient::poll(now)`, and blocks on `next_deadline()`. `FirmwareUpdater` has
deadlines of its own (the reconnect grace, the apply poll, the apply timeout),
and ADR-0003 gave it its own `poll(now)` and `next_deadline()` too. So every
application pumped two objects and merged two deadlines. The order mattered:
the client's poll first, then the updater's, with the same `now`. Each place
that pumped wrote it again: the README, `api.md`'s worked loop,
`dfu_app::UpdateRun`, the component harness and the hardware rig. Nothing
checked that a new one got the order right. The updater already holds a
reference to its client, and the lifetime rules already make the client
outlive it.

**No installed driver.** `smply::dfu_app::UpdateRun` drives an update from start
to finish: it notes events and acts on them after the poll returns, runs the
reconnect episode, sequences `rebind_transport()` before
`resume_after_reconnect()`, confirms, and waits on the right deadline. It
replaced the same hand-written loop in three examples. But ADR-0016 left
`smply::dfu_app` out of the installed package. Its reason was
`ReconnectPolicy`'s default numbers: measured on one bench, meaningless off it,
and not something a version promise should freeze. So an out-of-tree
application got the protocol and had to rewrite the loop, ordering rules
included, from `api.md`.

0.x allows a breaking change in a minor release (ADR-0016), and 1.0 will not.

## Decision

**1. One pump.** `FirmwareUpdater`'s deadlines run from `SmpClient::poll()`.
- Constructing an updater attaches it to its client, and its destructor
  detaches it.
- `SmpClient::poll(now)` does its own work as before (deadlines, then deferred
  work), then calls each attached updater with the same `now`, in the order
  they were attached. That is exactly the order every application used, so no
  timing changes.
- `SmpClient::next_deadline()` returns the earliest of its own deadline and
  every attached updater's.
- `FirmwareUpdater::poll()` and `FirmwareUpdater::next_deadline()` are removed
  in 0.4.0, without a deprecation release.

The mechanism is internal: `src/detail/client_participant.hpp`, reached through
`detail::ClientAccess`, which `SmpClient` befriends. Nothing a consumer can
name attaches to a client. ADR-0003's other decisions are untouched:
- the core is sans-IO;
- callbacks run from `poll()` or `on_bytes()`, never inside the call that
  started an operation;
- time enters only through `poll(now)`.

**2. `smply::run`, installed.** `UpdateRun`, `UpdateWait`, `ReconnectPolicy` and
`DispatcherWait`, with their hooks, settings and outcome types, move from
`support/dfu_app/` into an installed, exported target `smply::run`:
- headers in `include/smply/run/`, sources in `src/run/`;
- moved from `namespace smply::dfu_app` to `namespace smply`.

It is a separate target, as `smply::util` is, and for the same reason:
`DispatcherWait` reads `steady_clock` and waits on a condition variable, which
the core never does (ADR-0004). It links `smply::smply` and `smply::util`;
`libsmply` links neither it nor anything in it.

**3. ADR-0016's reason is kept, not overruled.** What a version promise must not
freeze is one bench's numbers. So the installed `ReconnectSettings` carries
**none**: its defaults are zero, which means "do not try to reconnect". An
`UpdateRun` whose application chose nothing gives up at the first
`ReconnectRequired`, and reports that it gave up. That is visible, conservative,
and nobody's measurement. The measured values (500 ms doubling to 8 s, six
attempts) move to `smply::dfu_app::bench_reconnect_settings()`, beside the
measurements that justify them. The examples use them. The library ships the
mechanism (the arithmetic, the episode, the ordering), and the application
supplies the policy.

`smply::dfu_app` keeps what is application policy or file I/O, which O4
settled stays out: `FileImageSource`, `UpdateInputs`, the console report and
the command-line glue. It is still not installed.

## Alternatives considered

**Deprecate first, remove before 1.0.** Keep `FirmwareUpdater::poll()` as a
`[[deprecated]]` call that does nothing, so 0.4 is source-compatible. Rejected
for being worse in practice:
- A call that silently does nothing is a hazard. A caller who still pumps
  twice would be harmless, but a caller who reads the updater's
  `next_deadline()` would get a meaningless answer.
- The breaking change still has to happen before 1.0, so it would be paid
  twice.
- Six call sites in the repository and a two-line change in an application
  do not justify a deprecation cycle.

**Keep two pumps, and document the merge.** Rejected: it freezes into 1.0 a rule
every application has to get right, and nothing can check that it does.

**A public "participant" interface on `SmpClient`.** Let any layer attach.
Rejected: the updater is the only layer that needs it, and a public extension
point is surface to freeze without a second user to design it against.

**Put `UpdateRun` in the core.** `UpdateRun` itself reads no clock and starts no
thread: time reaches it through `UpdateWait`. It could live in `libsmply`.
Rejected:
- it is a blocking driver, which a sans-IO core should not contain;
- `DispatcherWait`, the wait almost every application wants, could not come
  with it;
- a separate target keeps "the core links nothing that waits" checkable by
  `tools/check_public_headers.py`.

**Install `ReconnectPolicy` with its bench defaults.** Rejected for ADR-0016's
own reason: the defaults are a measurement on one radio and one platform, and
installing them would make that measurement a compatibility promise.

## Consequences

* **The pump is one line, and the merge is gone.** `client.poll(now)` and
  `client.next_deadline()`. A new place that pumps cannot get the order wrong.
* **Breaking in 0.4.0.** Callers delete `updater.poll(now)` and stop merging
  `updater.next_deadline()`; nothing replaces them. `dfu_app::UpdateRun`
  becomes `smply::UpdateRun`, and an application that relied on
  `ReconnectSettings{}` meaning "six attempts" must now say so. The CHANGELOG
  lists all three.
* **An updater must not outlive its client.** That was already the documented
  rule. A debug build now asserts it in `~SmpClient`, because a client
  destroyed first would leave a dangling pointer for `poll()` to call through.
* **An out-of-tree application gets the whole run.** `find_package(smply)` then
  `smply::run`, three hooks, and an `UpdateWait`, or `DispatcherWait`. The
  consumption check (`quality-gates.md` §13) builds and runs it from an
  install tree.
* **More installed surface.** `smply::run`'s headers are covered by the same
  promise as the core's from 1.0 on, and by `tools/check_public_headers.py`
  as a separate target now.
