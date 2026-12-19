#!/usr/bin/env bash
# Package the release archives and SHA256SUMS from the CI build artifacts.
#
# Usage: bash scripts/package-release.sh ARTIFACTS_DIR OUT_DIR [PLATFORM...]
#
# ARTIFACTS_DIR is what `gh run download RUN_ID -D ARTIFACTS_DIR -p 'disk-write-watch-*'` writes
# for a CI run (one subdirectory per artifact):
#
#   disk-write-watch-windows-x64/   disk-write-watch.exe, dww-workload.exe and the Qt DLLs and
#                                   plugins that windeployqt put next to them
#   disk-write-watch-linux-x64/     disk-write-watch, dww-workload, lib/, plugins/ and qt.conf
#                                   from scripts/bundle-qt-linux.sh
#   disk-write-watch-third-party-notices/   THIRD-PARTY-NOTICES.txt and LICENSES/ from
#                                   scripts/third-party-notices.sh
#
# LICENSE and README.md come from this checkout, and the version from its CMakeLists.txt, so run
# the script from a checkout of the commit that CI built.
#
# PLATFORM limits the run to some of windows-x64 and linux-x64 (for a local test); by default both
# are required. OUT_DIR must be empty or not exist. The script writes
#
#   disk-write-watch-VERSION-windows-x64.zip
#   disk-write-watch-VERSION-linux-x64.tar.gz
#   SHA256SUMS
#
# Each archive holds disk-write-watch-VERSION/ with the two executables, the Qt libraries and
# plugins, LICENSE, README.md, THIRD-PARTY-NOTICES.txt and LICENSES/ (the LGPL-3.0 and GPL-3.0
# texts). Before writing anything the script checks that the executables are x86-64 binaries for
# the platform, that Qt is the shared (dynamically linked) build of the version the notices
# describe, and that no Qt module the application must not ship is included: Qt Charts and
# Qt Graphs (GPL-3.0 or commercial only) and Qt Network (the application makes no network access).
# The archives are reproducible: entries are sorted, timestamps fixed (1970-01-01 in tar,
# 1980-01-01 in zip), owner and group 0, modes 0755 for the executables and 0644 otherwise,
# whatever the file system reports.
# Runs in Linux and Git Bash; needs Python 3.8+ (the archive and checksum code) and sha256sum.
set -euo pipefail

if [ "$#" -lt 2 ]; then
    echo "usage: bash scripts/package-release.sh ARTIFACTS_DIR OUT_DIR [PLATFORM...]" >&2
    exit 2
fi
artifacts=$1
out=$2
shift 2
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

version=$(sed -n 's/^project(disk-write-watch VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt" | head -n 1)
if [ -z "$version" ]; then
    echo "error: no project(disk-write-watch VERSION ...) found in $root/CMakeLists.txt" >&2
    exit 1
fi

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

"$python" -I - "$root" "$artifacts" "$out" "$version" "$@" <<'PY'
import gzip
import hashlib
import io
import os
import re
import struct
import sys
import tarfile
import zipfile

root, artifacts, out, version = sys.argv[1:5]
selected = sys.argv[5:]
NAME = "disk-write-watch"
PREFIX = f"{NAME}-{version}"
NOTICES = "THIRD-PARTY-NOTICES.txt"
QT_LICENSES = ["LICENSES/GPL-3.0-only.txt", "LICENSES/LGPL-3.0-only.txt"]
TAR_MTIME = 0  # 1970-01-01T00:00:00Z
ZIP_DATE = (1980, 1, 1, 0, 0, 0)  # earliest date a zip entry can hold
# Qt modules that must never be in an archive: Charts and Graphs have no LGPL option, and the
# application promises no network access.
FORBIDDEN = re.compile(r"Qt6(Charts|Graphs|Network)|(^|/)(tls|networkinformation)/", re.IGNORECASE)


def fail(message):
    sys.exit(f"error: {message}")


def read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError as e:
        fail(f"cannot read {path}: {e.strerror}")


def is_elf_x86_64(data):
    return data[:4] == b"\x7fELF" and data[4] == 2 and struct.unpack_from("<H", data, 18)[0] == 0x3E


def is_pe_x64(data):
    if data[:2] != b"MZ" or len(data) < 0x40:
        return False
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    return data[pe:pe + 4] == b"PE\0\0" and struct.unpack_from("<H", data, pe + 4)[0] == 0x8664


PLATFORMS = [
    # (asset suffix, executables, binary check, Qt Core, required files, archive type)
    ("windows-x64", ["disk-write-watch.exe", "dww-workload.exe"], is_pe_x64, "Qt6Core.dll",
     ["Qt6Gui.dll", "Qt6Widgets.dll", "platforms/qwindows.dll"], "zip"),
    ("linux-x64", ["disk-write-watch", "dww-workload"], is_elf_x86_64, "lib/libQt6Core.so.6",
     ["lib/libQt6Gui.so.6", "lib/libQt6Widgets.so.6", "lib/libQt6XcbQpa.so.6",
      "plugins/platforms/libqxcb.so", "qt.conf"], "tar.gz"),
]
known = [p[0] for p in PLATFORMS]
for s in selected:
    if s not in known:
        fail(f"unknown platform {s!r}; expected one of {known}")
platforms = [p for p in PLATFORMS if not selected or p[0] in selected]


def text_file(path):
    data = read(path)
    if b"\r\n" in data:
        fail(f"{path} has CRLF line endings; check out the repository with LF line endings")
    return data


license_text = text_file(os.path.join(root, "LICENSE"))
readme = text_file(os.path.join(root, "README.md"))
notices_dir = os.path.join(artifacts, f"{NAME}-third-party-notices")
notices = text_file(os.path.join(notices_dir, NOTICES))
m = re.search(rb"\n1\. Qt ([0-9]+\.[0-9]+\.[0-9]+)\n", notices)
if not m:
    fail(f"{NOTICES} names no Qt version; regenerate it with scripts/third-party-notices.sh")
qt_version = m.group(1).decode()
for marker in (f"{NAME} {version}: third-party notices", "GNU Lesser General Public License",
               f"qtbase-everywhere-src-{qt_version}.tar.xz", "2. ICU ", "3. Not included"):
    if marker.encode() not in notices:
        fail(f"{NOTICES} does not contain {marker!r}; regenerate it with scripts/third-party-notices.sh")
qt_licenses = [(name, text_file(os.path.join(notices_dir, name))) for name in QT_LICENSES]
if not qt_licenses[0][1].lstrip().startswith(b"GNU GENERAL PUBLIC LICENSE") or \
        not qt_licenses[1][1].lstrip().startswith(b"GNU LESSER GENERAL PUBLIC LICENSE"):
    fail(f"{notices_dir}/LICENSES does not hold the GPL-3.0 and LGPL-3.0 texts")


def write_tar_gz(path, entries):
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for arcname, data, mode in entries:
            info = tarfile.TarInfo(arcname)
            info.size = len(data)
            info.mode = mode
            info.mtime = TAR_MTIME
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            tar.addfile(info, io.BytesIO(data))
    with open(path, "wb") as f:
        with gzip.GzipFile(filename="", mode="wb", fileobj=f, compresslevel=9, mtime=0) as gz:
            gz.write(raw.getvalue())


def write_zip(path, entries):
    with zipfile.ZipFile(path, "w") as zf:
        for arcname, data, mode in entries:
            info = zipfile.ZipInfo(arcname, date_time=ZIP_DATE)
            info.create_system = 3  # Unix, so external_attr carries the file mode
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(info, data, compresslevel=9)


def walk(directory):
    """Files below directory as sorted paths with / separators."""
    found = []
    for dirpath, dirnames, filenames in os.walk(directory):
        for name in filenames:
            found.append(os.path.relpath(os.path.join(dirpath, name), directory).replace(os.sep, "/"))
    return sorted(found)


if os.path.isdir(out) and os.listdir(out):
    fail(f"{out} is not empty")
os.makedirs(out, exist_ok=True)

written = []
for suffix, executables, check, qt_core, required, kind in platforms:
    directory = os.path.join(artifacts, f"{NAME}-{suffix}")
    if not os.path.isdir(directory):
        fail(f"{directory} not found")
    names = walk(directory)
    for name in executables + [qt_core] + required:
        if name not in names:
            fail(f"{directory} has no {name}")
    core = read(os.path.join(directory, qt_core))
    build = re.search(rb"Qt ([0-9.]+) \(x86_64-little_endian-l?lp64 shared \(dynamic\) release build", core)
    if not build:
        fail(f"{qt_core} is not a shared (dynamically linked) x86-64 release build of Qt")
    if build.group(1).decode() != qt_version:
        fail(f"{qt_core} is Qt {build.group(1).decode()}, but {NOTICES} describes Qt {qt_version}")
    entries = []
    for name in names:
        if FORBIDDEN.search(name):
            fail(f"{directory}/{name}: this Qt module must not be shipped")
        if name.endswith((".pdb", ".debug")):
            fail(f"{directory}/{name}: debug symbols do not belong in the release")
        if name in (NOTICES, "LICENSE", "README.md") or name.startswith("LICENSES/"):
            fail(f"{directory}/{name}: comes from the notices artifact or the checkout, not the build")
        data = read(os.path.join(directory, name))
        if name in executables:
            if not check(data):
                fail(f"{directory}/{name} is not a {suffix} executable")
            mode = 0o755
        else:
            if name.endswith((".dll", ".so")) or ".so." in name:
                if not check(data):
                    fail(f"{directory}/{name} is not a {suffix} library")
            mode = 0o644
        entries.append((f"{PREFIX}/{name}", data, mode))
    entries += [
        (f"{PREFIX}/LICENSE", license_text, 0o644),
        (f"{PREFIX}/README.md", readme, 0o644),
        (f"{PREFIX}/{NOTICES}", notices, 0o644),
    ] + [(f"{PREFIX}/{name}", data, 0o644) for name, data in qt_licenses]
    entries.sort()
    archive = f"{PREFIX}-{suffix}.{kind}"
    (write_zip if kind == "zip" else write_tar_gz)(os.path.join(out, archive), entries)
    written.append(archive)
    print(f"{archive} (Qt {qt_version}):")
    for arcname, data, mode in entries:
        print(f"  {mode:o} {len(data):>10} {arcname}")

lines = []
for archive in sorted(written):
    digest = hashlib.sha256(read(os.path.join(out, archive))).hexdigest()
    lines.append(f"{digest}  {archive}\n")
with open(os.path.join(out, "SHA256SUMS"), "w", encoding="ascii", newline="\n") as f:
    f.writelines(lines)
print("SHA256SUMS:")
print("".join(lines), end="")
PY

cd "$out"
sha256sum --check --strict SHA256SUMS
