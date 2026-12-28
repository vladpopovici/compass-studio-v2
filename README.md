# compass-studio v2

A native viewer for COMPASS whole-slide images and their annotations, in C++ and
Qt 6. It needs no GPU, and uses one when there is one.

![The main window: a slide with nuclei, glands and an immune infiltrate outlined and coloured by group, the annotation tree on the left, the properties of the selected nucleus and the list of objects on the right](docs/screenshot.png)

*A computer-generated slide with invented annotations, not patient data.*

- Slides of up to about 200,000 x 200,000 px and millions of annotations, with panning
  that stays fluid on a laptop with integrated graphics.
- Polygons, lines and points by layer and group; click one to see and change its properties.
- Draw, reshape, move and copy objects, with undo that survives a restart.
- Your own annotation databases are edited directly; those of COMPASS are never changed.
- A list of objects to filter, sort and go through one by one; a measuring tool, an
  overview map and a scale bar.
- GeoJSON import and export in the format of QuPath.
- Everything stays on your machine: the application makes no network connections.

**State: in development.** It reads 8-bit RGB images. Label maps, multichannel images
and the final look come next. The browser version,
[compass-studio](https://github.com/vladpopovici/compass-studio), gets fixes only.
Decisions and measurements: [docs/decisions.md](docs/decisions.md).

## Build

Needs a C++20 compiler, CMake 3.25, Qt 6.8 or later (Widgets, OpenGL, Test), SQLite
and the OpenGL headers. c-blosc and earcut are downloaded while configuring.

    cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x/gcc_64
    cmake --build build
    ctest --test-dir build

`cd build && cpack` makes a `.deb` that brings its own Qt. It installs on the
distribution it was made on and later ones; on Wayland it runs through XWayland.

## Run

    build/compass-studio-v2 [SLIDE.zarr [STORE.ann.sqlite ...]]

| Option | Meaning |
|---|---|
| `--renderer cpu\|gpu\|auto` | what draws, instead of the choice saved in File > Settings; `auto` takes the GPU if there is one |
| `--all-annotations` | also add `SLIDE.*.ann.sqlite`, beside the image or in `../annot` |
| `--threads N` | threads for drawing |
| `--bench [--shots DIR]` | play fixed views with every group shown, print times as JSON |

Images and the annotation files of COMPASS are opened read-only.

## Editing

A database made here (Annotations > New database, or Save as new database) is edited
directly; the panel says "editable" beside its name. Annotations > Save database sets
the point that Revert to saved goes back to. Every edit is in the file at once, saved
or not.

A database of COMPASS says "read-only" and is never changed.
Edits go to `STORE.curation.sqlite` beside the annotation file, the same file the browser
version uses; both can have it open at once. It is created on the first edit, which asks
to make an editable copy of the layer. Every edit is stored at once and can be undone,
also after a restart.

| Key | |
|---|---|
| `V` | select: click, Shift+click adds or removes, Esc clears |
| `E` | edit shapes: drag a vertex, drag or click an edge to add one, Alt+click removes one, drag inside, or Alt+drag, to move |
| `P` `D` `R` `C` | draw a polygon, freehand, rectangle, ellipse |
| `L` `X` | draw a line, a point |
| `M` | measure a distance; nothing is stored |
| `Ctrl+M` | copy or move the selection to another layer or database |
| `F3`, `Shift+F3` | next and previous object of the list |
| `Del` | delete the selection; while drawing a polygon, its last vertex |
| `Ctrl+Z`, `Ctrl+Shift+Z` | undo, redo |
| `Ctrl+N`, `Ctrl+S`, `Ctrl+Shift+S`, `Ctrl+W` | new database, save, save as new, close |
| `[` `]` `B` `N` | annotations panel, properties panel, objects list, overview map |

The middle button always moves the slide. Right-click a database, layer or
group for its commands. Deleting a layer or group cannot be undone, and ends the undo
history of its database.

Annotations > Import and Export GeoJSON exchange files with QuPath: classes are groups,
measurements are attributes. Circles and point sets are neither shown nor exported.

## Source

- `src/image`: the Zarr v3 shard reader and the cache of decoded tiles
- `src/annot`: the SQLite store, the curation file (`sidecar`), geometry rules, GeoJSON, the scan behind the objects list and the in-memory shapes of a group
- `src/render`: what to draw (`tile_plan`, `marks`), and the CPU and GPU renderers
- `src/ui`, `src/app`: the window, the editor (`editor`, `tools`, `inspector`, `annotation_actions`), the command line and the benchmark
- `packaging`: the `.deb`

## Licence

MIT, see `LICENSE`. The package also contains Qt (LGPL 3) and others: `packaging/THIRD_PARTY.md`.
