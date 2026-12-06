# Name the build outputs PocketlumeOS.bin / PocketlumeOS.factory.bin / PocketlumeOS.elf
# instead of the default "firmware", and stamp the firmware version.
#
# The version is PL_VERSION from the environment (the release workflow sets it
# from the git tag, e.g. "1.12.0"), else `git describe` (e.g. "1.12.0-3-gab12cd3"),
# else "dev". It goes into a generated pl_version.h in the build folder, written
# only when it changes, so only the files that include it are rebuilt.
import os
import subprocess

Import("env")

env.Replace(PROGNAME="PocketlumeOS")


def _version():
    v = os.environ.get("PL_VERSION", "").strip()
    if not v:
        try:
            v = subprocess.run(
                ["git", "describe", "--tags", "--always", "--dirty"],
                cwd=env.subst("$PROJECT_DIR"),
                capture_output=True,
                text=True,
                timeout=10,
            ).stdout.strip()
        except (OSError, subprocess.SubprocessError):
            v = ""
    if v.startswith("v"):
        v = v[1:]
    v = "".join(c for c in v if c.isalnum() or c in ".-+_")[:31]
    return v or "dev"


gen_dir = os.path.join(env.subst("$BUILD_DIR"), "pl_version")
os.makedirs(gen_dir, exist_ok=True)
header = os.path.join(gen_dir, "pl_version.h")
text = '#pragma once\n#define PL_VERSION "%s"\n' % _version()
try:
    with open(header, encoding="utf-8") as f:
        old = f.read()
except OSError:
    old = None
if old != text:
    with open(header, "w", encoding="utf-8") as f:
        f.write(text)
env.Append(CPPPATH=[gen_dir])
