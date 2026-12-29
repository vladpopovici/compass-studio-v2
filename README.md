# compass-studio v2

A native viewer for [COMPASS](https://github.com/vladpopovici/COMPASS) whole-slide images 
and their annotations, in C++ and Qt 6. It needs no GPU, and uses one when there is one.

![The main window: a slide with nuclei, glands and an immune infiltrate outlined and coloured by group, the annotation tree on the left, the properties of the selected nucleus and the list of objects on the right](docs/screenshot.png)

*A computer-generated slide with invented annotations, not patient data.*

- Slides of up to about 200,000 x 200,000 px and millions of annotations, with panning
  that stays fluid on a laptop with integrated graphics.
- Polygons, lines and points by layer and group; click one to see and change its properties.
- Draw, reshape, move and copy objects, with undo that survives a restart.
- Your own annotation databases are edited directly; those of COMPASS are never changed.
- A list of objects to filter, sort and go through one by one; a measuring tool, an
  overview map and a scale bar.
- Masks (the object maps of COMPASS) over the slide; layers become masks and masks become layers.
- GeoJSON import and export in the format of QuPath.
- Everything stays on your machine: the application makes no network connections.

**State: in development.** It reads 8-bit RGB images. Multichannel images and the final
look come next. The browser version,
[compass-studio](https://github.com/vladpopovici/compass-studio), gets fixes only.

## Documentation

- [User guide](docs/user/index.md): installing, viewing, annotating, all commands and keys. The same
  text is the help in the application (F1).
- Developer guide: [building](docs/developer/building.md), [architecture](docs/developer/architecture.md),
  [file formats](docs/developer/file-formats.md), [changing the application](docs/developer/extending.md),
  [testing](docs/developer/testing.md), [releasing](docs/developer/releasing.md)
- [Decisions and measurements](docs/decisions.md)

## Quick start

Needs a C++20 compiler, CMake 3.25, Qt 6.8 or later, and the headers of SQLite and OpenGL.

    cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x/gcc_64
    cmake --build build
    build/compass-studio-v2 SLIDE.zarr --all-annotations

`cd build && cpack` makes a `.deb` that brings its own Qt.

## Licence

MIT, see `LICENSE`. The package also contains Qt (LGPL 3) and others: `packaging/THIRD_PARTY.md`.
