#!/usr/bin/env bash
# Copy the Qt libraries and plugins that Disk Write Watch needs next to the installed executables,
# so that the Linux release archive runs without a system Qt (the Linux counterpart of windeployqt).
#
# Usage: bash scripts/bundle-qt-linux.sh QT_PREFIX DIR
#
# QT_PREFIX is a Qt 6 installation for linux_gcc_64 from the Qt project's binary packages (CI
# installs qtbase and icu with aqtinstall). DIR holds the executables installed by
# `cmake --install` with CMAKE_INSTALL_RPATH='$ORIGIN/lib' (disk-write-watch and dww-workload).
# The script adds
#
#   DIR/lib/       the Qt and ICU shared libraries that the executable and the plugins need,
#                  found by following DT_NEEDED entries into QT_PREFIX/lib, copied as regular
#                  files under their SONAME (Qt's own RUNPATH is $ORIGIN, so they find each other)
#   DIR/plugins/   the xcb platform plugin and the plugin types that a desktop session loads with
#                  it (xcbglintegrations, platformthemes, platforminputcontexts, imageformats);
#                  their RUNPATH is $ORIGIN/../../lib
#   DIR/qt.conf    points Qt at plugins/
#
# Qt stays dynamically linked (LGPL-3.0): every Qt library is a separate file that users can
# replace. Libraries outside QT_PREFIX (glibc, libstdc++, X11/xcb, fontconfig, OpenGL, ...) are
# expected from the system and listed at the end. The script refuses Qt modules that are not
# available under the LGPL (Qt Charts, Qt Graphs) and modules the application must not use
# (Qt Network). Needs Python 3.8+ and readelf (binutils).
set -euo pipefail

if [ "$#" -ne 2 ]; then
    echo "usage: bash scripts/bundle-qt-linux.sh QT_PREFIX DIR" >&2
    exit 2
fi

python3 -I - "$1" "$2" <<'PY'
import os
import re
import shutil
import subprocess
import sys

qt, out = sys.argv[1:3]
EXECUTABLES = ["disk-write-watch", "dww-workload"]
# Plugin types a Qt Widgets application loads on an X11 (or XWayland) desktop. Single plugins are
# named; for the other types every plugin in the directory is bundled.
PLUGINS = ["platforms/libqxcb.so"]
PLUGIN_TYPES = ["xcbglintegrations", "platformthemes", "platforminputcontexts", "imageformats"]
FORBIDDEN = re.compile(r"Qt6(Charts|Graphs|Network)")


def fail(message):
    sys.exit(f"error: {message}")


def dynamic(path):
    """(NEEDED list, RUNPATH or None) from readelf -d."""
    text = subprocess.run(["readelf", "-d", path], check=True, capture_output=True, text=True).stdout
    needed = re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", text)
    runpath = re.findall(r"\((?:RUNPATH|RPATH)\)\s+Library (?:runpath|rpath): \[([^\]]*)\]", text)
    return needed, (runpath[0] if runpath else None)


qt_lib = os.path.join(qt, "lib")
if not os.path.isfile(os.path.join(qt_lib, "libQt6Core.so.6")):
    fail(f"{qt_lib} has no libQt6Core.so.6; is {qt} a Qt 6 linux_gcc_64 installation?")
for name in EXECUTABLES:
    if not os.path.isfile(os.path.join(out, name)):
        fail(f"{out} has no {name}; run cmake --install first")
for sub in ("lib", "plugins"):
    if os.path.exists(os.path.join(out, sub)):
        fail(f"{os.path.join(out, sub)} already exists")

plugins = list(PLUGINS)
for kind in PLUGIN_TYPES:
    directory = os.path.join(qt, "plugins", kind)
    if os.path.isdir(directory):
        plugins += [f"{kind}/{n}" for n in sorted(os.listdir(directory)) if n.endswith(".so")]
for rel in plugins:
    source = os.path.join(qt, "plugins", rel)
    if not os.path.isfile(source):
        fail(f"{source} not found")
    target = os.path.join(out, "plugins", rel)
    os.makedirs(os.path.dirname(target), exist_ok=True)
    shutil.copyfile(source, target)
    print(f"plugin   plugins/{rel}")

# Follow DT_NEEDED from the executables and plugins; bundle what Qt provides.
os.makedirs(os.path.join(out, "lib"))
queue = [os.path.join(out, n) for n in EXECUTABLES] + [os.path.join(out, "plugins", p) for p in plugins]
bundled, system = set(), {}
while queue:
    path = queue.pop()
    needed, _ = dynamic(path)
    for name in needed:
        if FORBIDDEN.search(name):
            fail(f"{path} needs {name}, which this application must not use")
        source = os.path.join(qt_lib, name)
        if os.path.exists(source):
            if name not in bundled:
                bundled.add(name)
                target = os.path.join(out, "lib", name)
                shutil.copyfile(os.path.realpath(source), target)
                queue.append(target)
        else:
            system.setdefault(name, set()).add(os.path.relpath(path, out))
for name in sorted(bundled):
    print(f"library  lib/{name}")

# Check that every file finds its neighbours without LD_LIBRARY_PATH.
expected = {name: "$ORIGIN/lib" for name in EXECUTABLES}
expected.update({os.path.join("lib", n): "$ORIGIN" for n in bundled})
expected.update({os.path.join("plugins", p): "$ORIGIN/../../lib" for p in plugins})
for rel, want in sorted(expected.items()):
    _, runpath = dynamic(os.path.join(out, rel))
    if runpath is None or want not in runpath.split(":"):
        fail(f"{rel}: RUNPATH is {runpath!r}, expected it to contain {want!r}")

with open(os.path.join(out, "qt.conf"), "w", encoding="ascii", newline="\n") as f:
    f.write("[Paths]\nPrefix = .\nPlugins = plugins\n")

print("Expected from the system (not bundled): " + " ".join(sorted(system)))
PY
