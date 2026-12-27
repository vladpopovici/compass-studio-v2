# compass-studio v2

A native viewer for COMPASS whole-slide images and their annotations, in C++ and
Qt 6. It needs no GPU, and uses one when there is one.

**State: a test window.** It opens an 8-bit RGB image, shows polygon annotations by
group, pans and zooms. Editing, points, lines, label maps, multichannel images and
the final look come next. Decisions and measurements: `docs/decisions.md`.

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

Files are opened read-only.

## Source

- `src/image`: the Zarr v3 shard reader and the cache of decoded tiles
- `src/annot`: the SQLite store and the in-memory polygons of a group
- `src/render`: what to draw (`tile_plan`, `marks`), and the CPU and GPU renderers
- `src/ui`, `src/app`: the window, the command line and the benchmark
