#!/usr/bin/env python3
"""Print release or skip for a main push. Replay a release with [PREVIOUS [REF]]."""

import re
import subprocess
import sys


def git(*args):
    return subprocess.check_output(["git", *args]).decode(errors="replace")


def releasable(message):
    subject, _, body = message.partition("\n")
    if re.search(r"^BREAKING[ -]CHANGE:", body, re.MULTILINE):
        return True
    header = re.match(r"([\w-]+)(?:\(([^()]+)\))?(!)?:\s", subject)
    if not header:
        return False
    kind, scope, breaking = header.groups()
    if breaking or (kind == "chore" and scope == "release"):
        return True
    return kind in ("feat", "fix", "perf", "security") and scope not in (
        "ci", "build", "test", "docs", "release-tooling"
    )


if git("rev-parse", "--is-shallow-repository").strip() == "true":
    sys.exit("Release decisions need full history and tags (checkout fetch-depth: 0).")

ref = sys.argv[2] if len(sys.argv) > 2 else "HEAD"
# Include lightweight tags and prereleases. With no reachable tag, --always gives a
# commit ID, so inspect the entire history. A rerun at an already tagged tip is empty.
if len(sys.argv) > 1:
    previous = sys.argv[1]
else:
    previous = git("describe", "--tags", "--match", "podrace-v*", "--abbrev=0", "--always", ref).strip()
    if not previous.startswith("podrace-v"):
        previous = None

commits = f"{previous}..{ref}" if previous else ref
messages = git("log", "--no-merges", "-z", "--format=%B", commits, "--")
print("release" if any(map(releasable, messages.split("\0"))) else "skip")
