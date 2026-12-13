#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check that a version tag may be released, and write its release notes.

Used by `.github/workflows/release.yml` (CONTRIBUTING.md, "Cutting a
release"). It refuses a tag unless:

  1. the tag is `v<major>.<minor>.<patch>`;
  2. `project(smply VERSION ...)` in CMakeLists.txt is that version, read from
     the working tree, or from `--ref` with `git show` (how a release is
     backfilled from main for a tag older than this script);
  3. CHANGELOG.md has a `## [X.Y.Z]` section with something in it, and the
     `[X.Y.Z]: <url>` link reference the version headings resolve through;
  4. the released commit is reachable from `--main` (default `origin/main`),
     so a release is never cut from an unmerged branch. `--skip-ancestry`
     turns this off for `tools/verify_gates.sh`, whose scratch copy has no
     history; nothing else should pass it.

`check_docs.py` R7 already holds the newest CHANGELOG release, SECURITY.md and
CMakeLists.txt to one version; this extends the same check to the tag.

The notes are the section's body. Relative links in it are made absolute
(`blob/<tag>/...` on the repository the link references name), because a
release page does not resolve them against the tree.

Usage:
    tools/release_notes.py v0.3.0                    check, notes to stdout
    tools/release_notes.py v0.3.0 -o notes.md        check, notes to a file
    tools/release_notes.py v0.1.0 --ref v0.1.0       version from the tag's tree
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

from check_docs import PROJECT_VERSION

REPO = Path(__file__).resolve().parent.parent

TAG = re.compile(r"^v(\d+)\.(\d+)\.(\d+)$")
LINK_REFERENCE = re.compile(r"^\[([^\]]+)\]:\s*(\S+)", re.M)
REPOSITORY_URL = re.compile(r"^(https://github\.com/[^/]+/[^/]+)/")
# A Markdown inline link whose target is a path in the repository: not a URL,
# not an anchor, not a mail address.
RELATIVE_LINK = re.compile(r"\]\((?!https?://|#|mailto:)([^)\s]+)\)")


class Refusal(Exception):
    """A reason the tag may not be released."""


def git(*args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(["git", *args], cwd=REPO, capture_output=True, text=True, check=False)


def project_version(ref: str | None) -> str:
    if ref is None:
        cmake = (REPO / "CMakeLists.txt").read_text(encoding="utf-8")
        where = "CMakeLists.txt"
    else:
        shown = git("show", f"{ref}:CMakeLists.txt")
        if shown.returncode != 0:
            raise Refusal(f"cannot read CMakeLists.txt at {ref}: {shown.stderr.strip()}")
        cmake = shown.stdout
        where = f"{ref}:CMakeLists.txt"
    match = PROJECT_VERSION.search(cmake)
    if not match:
        raise Refusal(f"{where}: no project(smply ... VERSION x.y.z) found")
    return ".".join(match.groups())


def changelog_section(changelog: str, version: str) -> tuple[str, str]:
    """The section body for `version`, and the repository URL its link names."""
    heading = re.compile(rf"^## \[{re.escape(version)}\][^\n]*\n", re.M)
    start = heading.search(changelog)
    if not start:
        raise Refusal(f"CHANGELOG.md: no '## [{version}]' section")
    # The body ends at the next version heading or at the link references.
    end = len(changelog)
    for boundary in (re.compile(r"^## ", re.M), LINK_REFERENCE):
        found = boundary.search(changelog, start.end())
        if found:
            end = min(end, found.start())
    body = changelog[start.end():end].strip()
    if not body:
        raise Refusal(f"CHANGELOG.md: the '## [{version}]' section is empty")

    references = dict(LINK_REFERENCE.findall(changelog))
    url = references.get(version)
    if url is None:
        raise Refusal(f"CHANGELOG.md: no '[{version}]: <url>' link reference for the heading")
    repository = REPOSITORY_URL.match(url)
    if not repository:
        raise Refusal(f"CHANGELOG.md: the [{version}] link {url} is not a GitHub repository URL")
    return body, repository.group(1)


def check_ancestry(commit: str, main: str) -> None:
    resolved = git("rev-parse", "--verify", "--quiet", f"{commit}^{{commit}}")
    if resolved.returncode != 0:
        raise Refusal(f"{commit} does not name a commit here")
    if git("rev-parse", "--verify", "--quiet", main).returncode != 0:
        raise Refusal(f"{main} does not exist here; fetch it, or name another with --main")
    if git("merge-base", "--is-ancestor", commit, main).returncode != 0:
        raise Refusal(f"{commit} is not on {main}; release only what has been merged")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tag", help="the version tag, e.g. v0.4.0")
    parser.add_argument("--ref", help="read CMakeLists.txt from this git ref, not the working tree")
    parser.add_argument("--changelog", type=Path, default=REPO / "CHANGELOG.md")
    parser.add_argument("--main", default="origin/main",
                        help="the branch the released commit must be on (default origin/main)")
    parser.add_argument("--skip-ancestry", action="store_true",
                        help="do not check the commit is on --main (tools/verify_gates.sh only)")
    parser.add_argument("-o", "--output", type=Path, help="write the notes here, not to stdout")
    args = parser.parse_args()

    try:
        tag = TAG.match(args.tag)
        if not tag:
            raise Refusal(f"{args.tag} is not a version tag of the form v<major>.<minor>.<patch>")
        version = ".".join(tag.groups())

        declared = project_version(args.ref)
        if declared != version:
            raise Refusal(f"the tag is {args.tag}, but project(VERSION) says {declared}")

        body, repository = changelog_section(args.changelog.read_text(encoding="utf-8"), version)

        if not args.skip_ancestry:
            check_ancestry(args.ref or "HEAD", args.main)
    except Refusal as refusal:
        print(f"release refused: {refusal}", file=sys.stderr)
        return 1

    notes = RELATIVE_LINK.sub(lambda link: f"]({repository}/blob/{args.tag}/{link.group(1)})", body)
    notes += "\n"
    if args.output:
        args.output.write_text(notes, encoding="utf-8")
    else:
        sys.stdout.write(notes)
    return 0


if __name__ == "__main__":
    sys.exit(main())
