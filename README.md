# compass-studio v2

A native viewer for COMPASS whole-slide images and their annotations, in C++ and
Qt 6. It needs no GPU, and uses one when there is one.

**State: a test window.** It opens an 8-bit RGB image, shows polygon annotations by
group, selects them, shows their properties and edits them. Points, lines, label maps,
multichannel images and the final look come next. Decisions and measurements: `docs/decisions.md`.

## Build

Needs a C++20 compiler, CMake 3.25, Qt 6.8 or later (Widgets, OpenGL, Test), SQLite
and the OpenGL headers. c-blosc and earcut are downloaded while configuring.

    cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x/gcc_64
    cmake --build build
    ctest --test-dir build

## Run

    build/compass-studio-v2 [SLIDE.zarr [STORE.ann.sqlite ...]]

| Option | Meaning |
|---|---|
| `--renderer cpu\|gpu\|auto` | what draws, instead of the choice saved in File > Settings; `auto` takes the GPU if there is one |
| `--all-annotations` | also add `SLIDE.*.ann.sqlite`, beside the image or in `../annot` |
| `--threads N` | threads for drawing |
| `--bench [--shots DIR]` | play fixed views with every group shown, print times as JSON |

Images and annotation files are opened read-only.

## Editing

Edits go to `STORE.curation.sqlite` beside the annotation file, the same file the browser
version uses; both can have it open at once. It is created on the first edit, which asks
to make an editable copy of the layer. Every edit is stored at once and can be undone,
also after a restart.

| Key | |
|---|---|
| `V` | select: click, Shift+click adds or removes, Esc clears |
| `E` | edit shapes: drag a vertex, drag or click an edge to add one, Alt+click removes one, drag inside to move |
| `P` `D` `R` `C` | draw a polygon, freehand, rectangle, ellipse |
| `Del` | delete the selection; while drawing a polygon, its last vertex |
| `Ctrl+Z`, `Ctrl+Shift+Z` | undo, redo |
| `[` `]` | annotations panel, properties panel |

The middle button always moves the slide. Right-click a layer to save or discard its edits.

## Source

- `src/image`: the Zarr v3 shard reader and the cache of decoded tiles
- `src/annot`: the SQLite store, the curation file (`sidecar`), geometry rules and the in-memory polygons of a group
- `src/render`: what to draw (`tile_plan`, `marks`), and the CPU and GPU renderers
- `src/ui`, `src/app`: the window, the editor (`editor`, `tools`, `inspector`), the command line and the benchmark
