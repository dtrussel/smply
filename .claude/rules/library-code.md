---
paths:
  - "include/**"
  - "src/**"
  - "transports/**"
  - "support/**"
  - "examples/**"
---

# Library and adapter code

Before changing code here, read the section of `docs/design.md` that covers
it, and its §11 robustness checklist. Most headings name their paths; the
management groups are §5 and the transport contract is §9. For code with no
section there, `docs/architecture.md` §10 says what each directory is.
`docs/security.md` lists the threats (`T<n>`) that
device-supplied data is bounded against; cite them rather than restating.

* A change under `include/smply/`, `src/smp/`, `src/dfu/` or `src/groups/`
  needs a `docs/` change in the same commit, or a `Docs-Impact: none` line in
  the PR body (`tools/check_docs.py` R1).
* A new top-level source directory must be added to `tools/sources.sh`, or the
  format and lint gates never see it.
* `transports/winrt_ble/`, `transports/serial_port/win32/` and
  `examples/winrt_ble_dfu/` are compiled only on Windows CI: read the
  "Windows half" caveats in `docs/handoff.md` before touching them.
