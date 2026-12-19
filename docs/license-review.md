# Dependency and licence review

Reviewed for the MVP on 2026-12-18 and for the 0.1.0 release archives on 2026-12-19. Disk Write
Watch's own code is MIT-licensed. The question is whether the Qt modules it uses let the
application keep that licence and be distributed as a binary without imposing more than LGPL
obligations for Qt itself.

## Qt modules used

| Module | Used for | Open-source licence |
|---|---|---|
| Qt Core | settings, strings, files, timers | LGPL-3.0 (or GPL-2.0/GPL-3.0) |
| Qt GUI | painting the charts (`QPainter`), images for screenshots | LGPL-3.0 (or GPL-2.0/GPL-3.0) |
| Qt Widgets | windows, table, tabs, dialogs | LGPL-3.0 (or GPL-2.0/GPL-3.0) |

Nothing else from Qt is used. Only `qtbase` is needed to build.

## Modules deliberately not used

| Module | Licence (Qt documentation, checked 2026-12-18) | Why not |
|---|---|---|
| Qt Charts | "available under commercial licenses from The Qt Company. In addition, it is available under the GNU General Public License, version 3." | No LGPL option. Distributing a binary that uses it under the open-source licence makes the combined work GPL-3.0. MIT source code may be combined with GPL code, but the distributed application would then have to be offered under GPL-3.0 terms, which is not the intent. |
| Qt Graphs | Same wording: commercial or GPL-3.0 only. | Same reason. |

The two charts (write rate and cumulative writes) are therefore a small custom widget painted with
`QPainter` from Qt GUI (`src/app/chart_widget.cpp`, about 200 lines).

## MIT compatibility

- **Source code.** The repository contains only MIT-licensed code written for this project. It does
  not include Qt source or binaries. Linking against LGPL-3.0 Qt does not change the licence of
  this project's source code.
- **Binary distribution.** Anyone shipping a build that contains Qt libraries must meet LGPL-3.0
  for those libraries (how the release archives do this: next section):
  1. **Dynamic linking.** Link Qt as shared libraries (the default for official Qt binaries, distro
     packages and `aqtinstall`; the CI builds do this). Do not link Qt statically unless the object
     files of the application are also provided for relinking.
  2. **Relinkability / replaceability.** The user must be able to replace the Qt libraries with a
     modified version. With shared libraries (`Qt6Core.dll`, `libQt6Widgets.so.6`) placed next to the
     executable or found through the system library path, this is satisfied. Do not use tamper
     protection that would prevent a replaced library from loading (LGPL-3.0 §4 installation
     information applies to "User Products").
  3. **Notices.** Ship the LGPL-3.0 and GPL-3.0 licence texts, state that the application uses Qt
     under LGPL-3.0, name the Qt version, and say where the corresponding Qt source can be obtained
     (download.qt.io or the distribution's source package) or include a written offer.
  4. **Third-party code inside Qt.** `qtbase` bundles components with their own licences (for example
     zlib, libpng, FreeType, HarfBuzz, PCRE2, double-conversion, md4c, and on Windows parts of
     ANGLE/Mesa when deployed). Copy their notices from Qt's "Licenses Used in Qt" documentation for
     the exact version and the plugins actually deployed (`windeployqt` output on Windows).
  5. **No additional restrictions.** The MIT licence of the application adds none.
- **Linux distribution packages** (Debian/Ubuntu `qt6-base-dev`) are LGPL-3.0 builds; a package
  that depends on the system Qt meets the obligations through the distribution.

## Release archives (from 0.1.0)

The archives on the Releases page are built by CI (`.github/workflows/ci.yml`, jobs `bundle-windows`,
`bundle-linux`, `notices`, `package`) from the Qt project's own Qt 6.8.3 binaries, installed with
aqtinstall (qtbase only; on Linux also the ICU libraries those binaries use). Point by point:

1. **Dynamic linking.** The executable links the Qt DLLs / shared objects; nothing is linked
   statically. `scripts/package-release.sh` refuses to package unless `Qt6Core` identifies itself
   as a "shared (dynamic)" build of the Qt version the notices name.
2. **Replaceability.** Each Qt library is a separate, unmodified file: next to `disk-write-watch.exe`
   on Windows, in `lib/` on Linux (found through RUNPATH `$ORIGIN/lib`, plugins through `qt.conf`).
   No signing or integrity check stops a replaced library from loading. `THIRD-PARTY-NOTICES.txt`
   explains how to replace them.
3. **Notices.** Every archive contains `LICENSES/LGPL-3.0-only.txt` and `LICENSES/GPL-3.0-only.txt`
   (copied from the Qt source) and `THIRD-PARTY-NOTICES.txt`, which states that Qt 6.8.3 is used
   under LGPL-3.0 and gives the URL and SHA-256 of the corresponding `qtbase` source tarball on
   download.qt.io. The *About the numbers* tab shows the Qt version and the LGPL notice at run time.
4. **Third-party code inside Qt.** `scripts/third-party-notices.sh` reads the `qt_attribution.json`
   files of that source tarball (checksum pinned) and writes the name, version, licence, copyright
   and licence text of every component listed for Qt Core, Qt GUI and Qt D-Bus (build scripts and
   Android, WebAssembly and macOS code left out), plus ICU 73.2's licence for the Linux archive.
   The list is a superset: some components are compiled into only one platform's build.
5. **What is left out.** `windeployqt` runs with `--skip-plugin-types generic,networkinformation,tls`
   so Qt Network is not deployed, and without the software OpenGL, D3D and DXC compilers. The
   packaging script fails if Qt Charts, Qt Graphs or Qt Network appears in an archive. The Microsoft
   Visual C++ runtime is not shipped; the Windows archive requires the Visual C++ Redistributable.

If the Qt version changes, update `QT_VERSION` in `ci.yml`, the pinned checksums in
`scripts/third-party-notices.sh` and the ICU tag; CI fails if they disagree.

**Conclusion.** MIT for the application plus dynamically linked LGPL-3.0 Qt Core, GUI and Widgets is
compatible. Adding Qt Charts or Qt Graphs would not be, under the open-source licences, unless the
binary were distributed under GPL-3.0.

## Platform APIs and runtimes

| Component | Licence / terms | Effect |
|---|---|---|
| Linux procfs, glibc | Kernel interface; glibc LGPL-2.1 (dynamic) | None on this project. |
| Windows API (`kernel32`, `psapi`) | Part of Windows | None. |
| MSVC C++ runtime (dynamic, `/MD`, required to match Qt) | Microsoft Visual Studio licence; redistributable | A Windows release must ship or require the Visual C++ Redistributable. |
| libstdc++ (GCC) | GPL-3.0 with the GCC Runtime Library Exception | The exception permits distribution under any licence. |

## Build and CI tools (not distributed)

| Tool | Licence |
|---|---|
| CMake | BSD-3-Clause |
| GCC, Clang, MSVC | Compilers only. |
| aqtinstall (downloads Qt in CI: Windows builds and both release bundles) | MIT |
| `actions/checkout`, `actions/upload-artifact`, `actions/download-artifact` | MIT; pinned to full commit SHAs in `.github/workflows/ci.yml`. |

## Demo workload and screenshots

`tools/demo_workload.cpp` and the test harness are written for this project (MIT). The screenshots
in `docs/screenshots/` are captures of this application on a GitHub Actions Ubuntu runner and
contain only that runner's process names.
