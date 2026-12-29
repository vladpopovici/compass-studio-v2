# Architecture

How the application is put together now. Why it is so is in the
[decision log](../decisions.md).

## Parts

| Folder | Contents | May use |
|---|---|---|
| `src/core` | thread pools, the `View` (what part of the slide is shown) | |
| `src/image` | reader of sharded Zarr v3 images, cache of decoded tiles | core |
| `src/annot` | databases, editing, geometry rules, GeoJSON, shapes in memory | core |
| `src/convert` | mask to outlines, layer to mask | core, image, annot |
| `src/render` | what to draw, and the CPU and GPU renderers | core, image, annot |
| `src/ui` | the window, panels, tools, help | all above |
| `src/app` | `main`, the command line, the benchmark | all above |

The first five make the library `compass_studio_core`. It uses Qt's Core, Gui and OpenGL, but no
widgets. `src/ui` is the library `compass_studio_ui`. The tests link to these libraries.

## From file to screen

1. `ZarrPyramid` opens an image and reads one tile at a time, from any thread. Tiles are 512 px
   as COMPASS writes them.
2. `TileCache` keeps decoded tiles, up to 768 MB, and reads wanted ones on threads of its own. It
   signals each arrival.
3. `AnnotationStore` reads a whole group when it is first shown. The result is a `PolygonSet`, which
   never changes: shapes sorted by place and size, with simplified copies of large ones.
4. `Canvas` holds the view, a `Scene` (groups and their style) and one of two surfaces.
5. For each frame, `planTiles` chooses the tiles, with coarser ones in place of those not there yet.
   `drawOnCpu` or `GpuRenderer::draw` then draws the plan and the scene.

While the slide moves, no database is queried and no file is read on the main thread. Keep
it so: this is what makes panning fluid.

Masks go the same way: `LabelMap` opens one, `MaskPanel` says which labels have which colour, and `Canvas`
has a `TileCache` for each mask that is shown. Labels are not blended or smoothed: a mask pixel is a
square of one colour. Tiles of background only are neither kept nor drawn.

## Two renderers, one picture

Both get the same plan, scene and view. Objects too small to see are drawn as single-pixel marks by
the same code, `marks`. A change to one renderer needs the same change in the other;
`linesAndPointsAreDrawn` and others in `tests/core_tests.cpp` cover the CPU, so compare the GPU by eye
or with `--bench --shots`.

Machines without OpenGL 3.3, or with a driver that itself draws on the CPU, get the CPU renderer.

## Editing

- `Sidecar` stores edits in a database: each action is one entry in a log, with its inverse. It serves
  both cases: a second file beside a database of COMPASS, or a database made here.
- `Editor` holds the selection and the undo history, and asks before a layer is copied. All
  edits of the user interface go through it.
- `Tools` turns the mouse into edits. It draws on a transparent widget over the slide, so the picture
  below need not be drawn again.
- `AnnotationPanel` holds what is loaded. Changed objects are left out of the large set and drawn from
  a small one of their own.

After an edit, the entry in the log is read back and shown, as are the entries of other programs,
which are looked for once a second. There is one way for changes to reach the screen.

## Threads

The main thread does the user interface and drawing; the renderers use `parallelFor` for help. All
else runs elsewhere:

- reading tiles: threads of `TileCache`
- reading and counting groups: `AnnotationPanel`
- the objects list: `ObjectList`
- long edits, import, export and conversion of masks: `Editor::inBackground`, with a progress window that can cancel;
  `parallelTasks` spreads the work

Results come back to the main thread through queued signals or `QMetaObject::invokeMethod`.
`PolygonSet` is passed as `shared_ptr<const …>` and needs no lock. `Sidecar` is not
thread-safe, but may be used from one thread after another.

## Help

The files in `docs/user` are built into the program as Qt resources, so the guide on GitHub and the
help are the same text. `HelpWindow` shows them. A widget names its page with
`HelpWindow::setTopic`; **F1** looks for the nearest one around the widget in use.

## Settings

Stored with `QSettings`: `Settings` for the settings dialog, and single values, such as the last
folder, where they are used.
