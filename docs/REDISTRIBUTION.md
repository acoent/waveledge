# Redistribution and library replacement

Waveledge 1.0.0 uses the shared x64 MSVC 2022 builds of Qt Base and Qt Image Formats 6.11.2 with PySide6 Essentials and Shiboken6 6.11.2. The portable distribution keeps these libraries and Python binding loaders in `_internal` as separate files. The Windows executable loads them at run time. Waveledge imposes no restriction on modification of its copy of the Qt libraries, or reverse engineering for debugging such modifications. [GNU LGPL v3](https://www.gnu.org/licenses/lgpl-3.0.en.html) · [Qt LGPL guidance](https://doc.qt.io/qt-6/lgpl.html)

## Corresponding source

The [1.0.0 release](https://github.com/acoent/waveledge/releases/tag/v1.0.0) provides the exact versioned upstream source archives in the corresponding-source ZIP alongside the portable binaries, when published. The archives include the libraries' build systems and sources, and the Waveledge release tag includes the app code, PyInstaller spec, and dependency pins. These are the original upstream archives.

| Archive | SHA-256 |
| --- | --- |
| [Qt Base 6.11.2](https://download.qt.io/archive/qt/6.11/6.11.2/submodules/qtbase-everywhere-src-6.11.2.tar.xz) | `5b2e00eccaf5a4d8c14134ffa0ea8dfd0a35ae1ffc7f8d87fa4305a1ed23cf22` |
| [Qt Image Formats 6.11.2](https://download.qt.io/archive/qt/6.11/6.11.2/submodules/qtimageformats-everywhere-src-6.11.2.tar.xz) | `cecd8900f34b6550076309bc94f62f828008b633a4239e0a08c86788f41001f8` |
| [PySide6 and Shiboken6 6.11.2](https://download.qt.io/official_releases/QtForPython/pyside6/PySide6-6.11.2-src/pyside-setup-everywhere-src-6.11.2.zip) | `c0fdd62b91a1d36d5ee2e1fb71050a32fbc93fcdeef0fdcb41d29afaaf00d9b5` |

## Run with a compatible replacement

1. Exit Waveledge using the tray menu. Copy the extracted portable folder to a writable location and work in that copy.
2. Build the Qt modules from the supplied sources as shared x64 MSVC release libraries. Use an ABI-compatible configuration and build Qt Base before Qt Image Formats. Replace the matching `Qt6*.dll` files in `_internal\PySide6` and the matching plugins in `_internal\PySide6\plugins` together. Preserve the shipped directory layout. [Building Qt on Windows](https://doc.qt.io/qt-6/windows-building.html)
3. To replace Qt for Python, build PySide6 and Shiboken6 against that Qt installation. Use compatible x64 CPython 3.13 bindings. In `_internal\PySide6` and `_internal\shiboken6`, replace the corresponding binding `.pyd` and `.dll` files and the provided Python loaders. Keep runtime libraries and plugins from compatible builds. [Building Qt for Python](https://doc.qt.io/qtforpython-6.11/building_from_source/index.html)
4. Run `Waveledge.exe` in your copy. If you need to repackage with a differently configured ABI, install your locally built packages in the build environment and rerun `build.bat`, retaining the shared-library layout in the spec.

The MIT license covers Waveledge’s original code and assets. The `licenses` directory shipped with the portable build contains the LGPL and GPL texts, upstream attributions, and component license texts. Retain the notices and corresponding source access when redistributing the portable package. See [third-party notices](../THIRD-PARTY-NOTICES.md).
