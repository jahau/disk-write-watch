#!/usr/bin/env bash
# Generate the licence files that go into every release archive.
#
# Usage: bash scripts/third-party-notices.sh QT_VERSION QT_SOURCE_TARBALL ICU_LICENSE OUT_DIR
#
#   QT_VERSION          the Qt version the release binaries are built with (ci.yml: QT_VERSION)
#   QT_SOURCE_TARBALL   qtbase-everywhere-src-QT_VERSION.tar.xz from
#                       https://download.qt.io/archive/qt/MAJOR.MINOR/QT_VERSION/submodules/
#   ICU_LICENSE         icu4c/LICENSE of the ICU release that the Qt project's Linux binaries of
#                       QT_VERSION bundle (https://github.com/unicode-org/icu, tag release-MAJOR-MINOR)
#
# Both downloads are checked against the SHA-256 values pinned below, so a Qt update must update
# them here. OUT_DIR must be empty or not exist. The script writes
#
#   OUT_DIR/THIRD-PARTY-NOTICES.txt   how Qt is used (LGPL-3.0, dynamic linking, where its source
#                                     is, how to replace it), then the name, version, licence,
#                                     copyright and licence text of every third-party component
#                                     that qt_attribution.json lists for Qt Core, Qt GUI and
#                                     Qt D-Bus (the qtbase modules and plugins the archives
#                                     contain), then ICU (Linux archive)
#   OUT_DIR/LICENSES/LGPL-3.0-only.txt and GPL-3.0-only.txt, copied from the Qt source
#
# Build-system files and code for other platforms (Android, WebAssembly, macOS) are left out;
# the rest is listed for both archives, even where one platform's build does not compile it in.
# Output is sorted and uses LF line endings. Runs in Linux and Git Bash; needs Python 3.8+.
set -euo pipefail

if [ "$#" -ne 4 ]; then
    echo "usage: bash scripts/third-party-notices.sh QT_VERSION QT_SOURCE_TARBALL ICU_LICENSE OUT_DIR" >&2
    exit 2
fi
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

python=
for candidate in python3 python; do
    if "$candidate" -c 'import sys; sys.exit(sys.version_info < (3, 8))' >/dev/null 2>&1; then
        python=$candidate
        break
    fi
done
if [ -z "$python" ]; then
    echo "error: Python 3.8 or newer is required" >&2
    exit 1
fi

"$python" -I - "$root" "$@" <<'PY'
import hashlib
import json
import os
import posixpath
import re
import sys
import tarfile

root, qt_version, tarball, icu_license, out = sys.argv[1:6]

# Pinned inputs: Qt version -> (SHA-256 of the qtbase source tarball, ICU version, SHA-256 of ICU's LICENSE).
PINNED = {
    "6.8.3": (
        "56001b905601bb9023d399f3ba780d7fa940f3e4861e496a7c490331f49e0b80",
        "73.2",
        "f3005e195ff74d8812cc1f182a1c446fab678d70a10e3dada497585befee5416",
    ),
}
MODULES = {"qtcore", "qtgui", "qtdbus"}
# Entries of those modules that are not in a Windows or Linux build: CMake helper scripts used only
# while building Qt, and Android, WebAssembly and macOS code.
NOT_SHIPPED = {
    "extra-cmake-modules", "kwin", "android-native-style", "android-gradle-wrapper", "dejayvu",
    "cocoa-platform-plugin", "qeventdispatcher_cf",
}
REPO = "https://github.com/jahau/disk-write-watch"
RULE = "-" * 78 + "\n"


def fail(message):
    sys.exit(f"error: {message}")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def text(data):
    try:
        s = data.decode("utf-8")
    except UnicodeDecodeError:
        s = data.decode("latin-1")
    s = s.replace("\r\n", "\n").replace("\r", "\n").lstrip("\ufeff")
    return s.rstrip() + "\n"


if qt_version not in PINNED:
    fail(f"Qt {qt_version} is not pinned in scripts/third-party-notices.sh; add its checksums")
qt_sha, icu_version, icu_sha = PINNED[qt_version]
if sha256(tarball) != qt_sha:
    fail(f"{tarball}: SHA-256 is not {qt_sha} (qtbase-everywhere-src-{qt_version}.tar.xz)")
if sha256(icu_license) != icu_sha:
    fail(f"{icu_license}: SHA-256 is not {icu_sha} (ICU {icu_version} icu4c/LICENSE)")
with open(os.path.join(root, "CMakeLists.txt"), encoding="utf-8") as f:
    m = re.search(r"project\(disk-write-watch VERSION ([0-9.]+)", f.read())
if not m:
    fail("no project(disk-write-watch VERSION ...) in CMakeLists.txt")
version = m.group(1)
if os.path.isdir(out) and os.listdir(out):
    fail(f"{out} is not empty")

prefix = f"qtbase-everywhere-src-{qt_version}/"


def read_members(wanted):
    """Contents of the tarball members for which wanted(path relative to the source root) is true."""
    found = {}
    with tarfile.open(tarball, "r:xz") as tar:
        for member in tar:
            if member.isfile() and member.name.startswith(prefix):
                rel = member.name[len(prefix):]
                if wanted(rel):
                    found[rel] = tar.extractfile(member).read()
    return found


first = read_members(lambda rel: rel.endswith("qt_attribution.json") or rel.startswith("LICENSES/"))
entries = []
for path in sorted(p for p in first if p.endswith("qt_attribution.json")):
    data = json.loads(first[path].decode("utf-8"), strict=False)
    for entry in data if isinstance(data, list) else [data]:
        entry["_dir"] = posixpath.dirname(path)
        entries.append(entry)
kept = [e for e in entries if e.get("QDocModule") in MODULES and e["Id"] not in NOT_SHIPPED]
print(f"{len(kept)} of {len(entries)} qt_attribution.json entries kept; left out:",
      ", ".join(sorted(e["Id"] for e in entries if e not in kept)))


def resolve(entry, name):
    return posixpath.normpath(posixpath.join(entry["_dir"], name))


def license_paths(entry):
    files = entry.get("LicenseFiles") or ([entry["LicenseFile"]] if entry.get("LicenseFile") else [])
    if files:
        return [resolve(entry, f) for f in files]
    # No file of its own: the SPDX texts that Qt keeps in LICENSES/.
    ids = [t for t in re.split(r"[\s()]+", entry["LicenseId"]) if t and t not in ("AND", "OR", "WITH")]
    return [f"LICENSES/{i}.txt" for i in ids]


needed = set()
for e in kept:
    needed.update(license_paths(e))
    if e.get("CopyrightFile"):
        needed.add(resolve(e, e["CopyrightFile"]))
needed.update({"LICENSES/LGPL-3.0-only.txt", "LICENSES/GPL-3.0-only.txt"})
files = dict(first)
files.update(read_members(lambda rel: rel in needed and rel not in first))
missing = sorted(needed - set(files))
if missing:
    fail("not in the Qt source tarball: " + ", ".join(missing))

notices = []
w = notices.append
title = f"disk-write-watch {version}: third-party notices"
w(f"{title}\n{'=' * len(title)}\n\n")
w(f"""Disk Write Watch is licensed under the MIT licence (see LICENSE). The release archives also
contain Qt and, in the Linux archive, ICU. Each keeps its own licence, given below.

Source code of Disk Write Watch: {REPO} (tag v{version}).

{RULE}1. Qt {qt_version}
{RULE}
Files: the Qt libraries and plugins in the archive.
  Windows: Qt6Core.dll, Qt6Gui.dll, Qt6Widgets.dll and the plugin folders next to them
  (platforms/, styles/, imageformats/).
  Linux:   lib/libQt6Core.so.6, lib/libQt6Gui.so.6, lib/libQt6Widgets.so.6, lib/libQt6DBus.so.6,
           lib/libQt6XcbQpa.so.6 and plugins/.

Copyright (C) The Qt Company Ltd. and other contributors.

Disk Write Watch uses the Qt Core, Qt GUI and Qt Widgets modules of Qt {qt_version} (on Linux also
Qt D-Bus and the XCB platform support they depend on) under the GNU Lesser General Public License
version 3: LICENSES/LGPL-3.0-only.txt, which supplements the GNU General Public License version 3
in LICENSES/GPL-3.0-only.txt. It uses no Qt module that is available only under the GPL or a
commercial licence (such as Qt Charts or Qt Graphs).

The Qt files are the unmodified binaries of the Qt project's Qt {qt_version} release for Windows x64
(MSVC 2022) and Linux x64 (GCC), from download.qt.io. Their complete corresponding source code is
the qtbase module of the same release:

  https://download.qt.io/archive/qt/{'.'.join(qt_version.split('.')[:2])}/{qt_version}/submodules/qtbase-everywhere-src-{qt_version}.tar.xz
  SHA-256 {qt_sha}

Qt is linked dynamically, and each Qt library is a separate file. You may replace them with your
own build of Qt {'.'.join(qt_version.split('.')[:2])} (compiled with a compatible compiler and the
same configuration options): on Windows put the DLLs next to disk-write-watch.exe, on Linux put the
.so files in lib/ (the executable looks there through its RUNPATH $ORIGIN/lib) and the plugins in
plugins/. Nothing in Disk Write Watch prevents a modified library from loading. To rebuild Disk
Write Watch itself against another Qt, use its source code (link above).

The Qt libraries contain third-party code under its own licences. The list below covers the
third-party code that Qt's qt_attribution.json files name for Qt Core, Qt GUI and Qt D-Bus, as
shipped in the qtbase source above; not every item is compiled into both platforms' builds (for
example, Wintab and IAccessible2 are Windows-only and the XCB code is Linux-only).

""")
for e in sorted(kept, key=lambda e: (e["Name"].lower(), e["Id"])):
    w(RULE)
    w(f"{e['Name']}" + (f" {e['Version']}" if e.get("Version") else "") + "\n")
    w(RULE)
    if e.get("QtUsage"):
        w(f"Use in Qt: {' '.join(e['QtUsage'].split())}\n")
    if e.get("Homepage"):
        w(f"Homepage: {e['Homepage']}\n")
    w(f"Licence: {e['License']} ({e['LicenseId']})\n")
    copyright_lines = e.get("Copyright")
    if isinstance(copyright_lines, str):
        copyright_lines = copyright_lines.splitlines()
    if e.get("CopyrightFile"):
        copyright_lines = text(files[resolve(e, e["CopyrightFile"])]).splitlines()
    if copyright_lines:
        w("Copyright:\n" + "".join(f"  {line.strip()}\n" for line in copyright_lines if line.strip()))
    for path in license_paths(e):
        w(f"\nLicence text ({path} in the Qt source):\n\n")
        w(text(files[path]))
    w("\n")

with open(icu_license, "rb") as f:
    icu_text = text(f.read())
w(f"""{RULE}2. ICU {icu_version} (Linux archive only)
{RULE}
Files: lib/libicuuc.so.{icu_version.split('.')[0]}, lib/libicui18n.so.{icu_version.split('.')[0]}, lib/libicudata.so.{icu_version.split('.')[0]}, as shipped with the Qt project's
Linux binaries of Qt {qt_version}. Source: https://github.com/unicode-org/icu/releases (release {icu_version}).
Licence: Unicode License (ICU), including the third-party licences ICU lists:

{icu_text}
{RULE}3. Not included
{RULE}
The Windows archive does not contain the Microsoft Visual C++ runtime. It needs the Microsoft
Visual C++ 2015-2022 Redistributable (x64), which Microsoft distributes under its own terms.
The Linux archive uses the system's C and C++ runtime, X11/XCB, OpenGL/EGL, fontconfig, FreeType,
GLib and D-Bus libraries, which are not included.
""")

os.makedirs(os.path.join(out, "LICENSES"), exist_ok=True)
with open(os.path.join(out, "THIRD-PARTY-NOTICES.txt"), "w", encoding="utf-8", newline="\n") as f:
    f.write("".join(notices))
for name in ("LGPL-3.0-only.txt", "GPL-3.0-only.txt"):
    with open(os.path.join(out, "LICENSES", name), "w", encoding="utf-8", newline="\n") as f:
        f.write(text(files[f"LICENSES/{name}"]))
size = os.path.getsize(os.path.join(out, "THIRD-PARTY-NOTICES.txt"))
print(f"wrote {out}/THIRD-PARTY-NOTICES.txt ({size} bytes) and {out}/LICENSES/")
PY
