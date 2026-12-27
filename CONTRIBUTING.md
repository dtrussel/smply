<!-- SPDX-License-Identifier: Apache-2.0 -->

# Contributing to smply

Thank you for looking. This file is the front door; the working guide is
[`docs/handoff.md`](docs/handoff.md), and it is short enough to read first.

## How work is organised

Open work is in [GitHub Issues](https://github.com/dtrussel/smply/issues)
([ADR-0028](docs/decisions/ADR-0028-github-issues-as-the-tracker.md)), and
[`docs/roadmap.md`](docs/roadmap.md) has the current state and the open
questions. A change works one issue, stays inside it, and closes it with
`Closes #<n>`. Anything else it finds becomes a new issue. History is in git,
and the reasoning behind a change belongs in its commit message
([ADR-0018](docs/decisions/ADR-0018-maintenance-process.md)).

Documentation is part of the product. A change that makes
[`architecture.md`](docs/architecture.md), [`design.md`](docs/design.md) or
[`api.md`](docs/api.md) wrong updates them in the same commit. An architectural
decision is changed by a new ADR that supersedes the old one, never by editing
it ([`docs/decisions/`](docs/decisions/)).

## Building and checking

Every CI configuration has a CMake preset; `cmake --list-presets` lists them.
Before sending a change, the checks in the README's
[Checks](README.md#checks) section must pass, on every Linux preset rather
than one: GCC and Clang reject different things. Some checks need tools a
fresh machine lacks:

```sh
apt-get update && apt-get install -y cppcheck libclang-rt-18-dev && pip install gcovr
```

Without them the scripts skip what they cannot run, locally. CI runs with
`CI=true`, which turns every such skip into a failure; set it yourself to see
what CI will. What each gate enforces, and why, is in
[`docs/quality-gates.md`](docs/quality-gates.md).

## Claude Code

The repository carries a shared Claude Code setup: `CLAUDE.md`, vendored skills
in `.claude/skills/`, path-scoped rules and a formatting hook. Nothing needs
installing per developer. [`docs/agents/skills.md`](docs/agents/skills.md) says
what is there and how it is updated.

## Cutting a release

1. On a branch: move `[Unreleased]` in `CHANGELOG.md` under a dated
   `## [X.Y.Z] - YYYY-MM-DD` heading, add the `[X.Y.Z]:` compare link and
   point `[Unreleased]:` at the new tag, set `project(VERSION X.Y.Z)` in
   `CMakeLists.txt`, and move `SECURITY.md`'s supported row if the minor
   changed. `tools/check_docs.py` R7 fails until all three agree.
2. Merge it to `main`.
3. Tag the merge commit and push the tag:
   `git tag -a vX.Y.Z -m "smply X.Y.Z" && git push origin vX.Y.Z`.

[`release.yml`](.github/workflows/release.yml) then checks the tag
(`tools/release_notes.py`: the version, the CHANGELOG section, and that the
commit is on `main`), builds and tests it, and publishes the GitHub release
with that CHANGELOG section as its notes and the SBOM attached. A refused tag
publishes nothing; delete it, fix the cause on `main` and tag again.

Releases tagged before `release.yml` existed (v0.1.0 to v0.3.0) get their page
from **Actions → release → Run workflow** with the tag as input. That run uses
`main`'s workflow and `main`'s CHANGELOG, and does not rebuild the old commit.
Re-running either path replaces the release's notes and assets.

## Pull requests

The template asks what changed and why, which docs changed, and which checks
you ran. If a change to code under `include/smply/`, `src/smp/`, `src/dfu/` or
`src/groups/` really needs no documentation change, the documentation gate
accepts a line in the PR body starting with `Docs-Impact: none` followed by the
reason on the same line.

Protocol behaviour is traced to Zephyr and MCUboot sources and documentation
only ([`docs/protocol-notes.md`](docs/protocol-notes.md)). Security issues go
through [`SECURITY.md`](SECURITY.md), not a public issue.
