# Third-party software in the compass-studio v2 package

compass-studio itself is under the MIT licence (`LICENSE`).

| | Licence | How it is used |
|---|---|---|
| Qt 6 (Core, Gui, Widgets, OpenGL, OpenGLWidgets, D-Bus, X11 and Wayland support, and their plugins) | LGPL 3 | unchanged shared libraries in `lib/`; you may replace them with your own build |
| Libraries that come with Qt's binaries, among them ICU | see https://doc.qt.io/qt-6/licenses-used-in-qt.html | inside or beside the Qt libraries |
| c-blosc with BloscLZ, bitshuffle, LZ4, zlib and Zstandard | BSD and zlib licences | linked in |
| earcut.hpp | ISC | linked in |
| SQLite | public domain | the library of the system |

Qt's sources: https://download.qt.io/archive/qt/. The texts of the licences are in the
folder `licenses` beside this file; those of the LGPL 3 and the GPL 3, which it builds
on, are also on every Debian and Ubuntu system in `/usr/share/common-licenses`.
