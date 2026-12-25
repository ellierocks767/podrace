#!/usr/bin/env python3
"""Exit 0 when nothing the emulator is built from changed: PREVIOUS [REF] [--tests].

A change to the launcher, the PC version, docs or CI must not compile the emulator again. The
release workflow and the Linux package script do both jobs, so only their emulator parts count.
REF defaults to HEAD. --tests also counts the pull request checks' own emulator job.
"""

import re
import subprocess
import sys

RELEASE = ".github/workflows/podrace-release.yml"
CHECKS = ".github/workflows/podrace-checks.yml"
LINUX_PACKAGE = "Tools/podrace-package-linux.sh"
# Everything else counts. Data/Sys is packaged fresh each time.
NOT_EMULATOR = ("Launcher", "Tools/podrace", "Data/Sys", "docs", ".github/workflows", "*.md", LINUX_PACKAGE)


def git(*args):
    return subprocess.run(["git", *args], check=True, capture_output=True, encoding="utf-8").stdout


def without_comments(text):
    return "\n".join(line.rstrip() for line in text.splitlines() if not line.lstrip().startswith("#"))


def jobs(workflow):
    return re.split(r"(?m)^(?=  [\w-]+:$)", without_comments(workflow))


def emulator_steps(workflow):
    """The runners and the steps that differ when the emulator builds from source."""
    kept = []
    for job in jobs(workflow):
        if not re.match(r"  (linux|windows):$", job, re.MULTILINE):
            continue
        head, *steps = re.split(r"(?m)^(?=      - )", job)
        kept += [line.split(" #")[0] for line in head.splitlines() if "runs-on:" in line]
        kept += [step.rstrip() for step in steps if "emulator_from == ''" in step]
    if len(kept) < 4:
        sys.exit(f"{RELEASE}: could not find the emulator's build steps. Update {sys.argv[0]}.")
    return kept


def emulator_tests(workflow):
    return [job for job in jobs(workflow) if job.startswith("  emulator:")]


def emulator_package(script):
    return [
        line for line in without_comments(script).splitlines()
        if not re.search(r"podrace-pc|PODRACE_PC|dxvk|Launcher/pc|Launcher/licenses", line, re.IGNORECASE)
    ]


def reason(previous, ref, tests):
    """Why the emulator has to build, or None."""
    changed = git("diff", "--name-only", previous, ref, "--", ".", *(f":!{p}" for p in NOT_EMULATOR)).split("\n")
    if changed[0]:
        return changed[0]
    parts = [(RELEASE, emulator_steps), (LINUX_PACKAGE, emulator_package)]
    if tests:
        parts.append((CHECKS, emulator_tests))
    for path, part in parts:
        if part(git("show", f"{previous}:{path}")) != part(git("show", f"{ref}:{path}")):
            return f"the emulator's part of {path}"
    return None


if __name__ == "__main__":
    refs = [arg for arg in sys.argv[1:] if arg != "--tests"]
    why = reason(refs[0], refs[1] if len(refs) > 1 else "HEAD", "--tests" in sys.argv)
    print(f"Emulator changed: {why}" if why else "Emulator unchanged.")
    sys.exit(1 if why else 0)
