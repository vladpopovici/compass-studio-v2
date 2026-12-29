# compass-studio v2: decision log

The native version. The browser version keeps its own log; a decision there does not
bind this one. First entry 2026-12-27.

Since 2026-12-27 new features go here only; the browser version is in maintenance mode
(chosen by the owner).

## Requirements (owner, 2026-12-27)

- Everything the browser version does, with the same image format, annotations and
  annotation editing.
- File > Open for `.zarr` images, File > Open annotation, File > Load all annotations.
  Annotations fill a panel with every group unticked.
- No GPU required; use one if available. Laptops and desktops alike.
- The look may differ from the browser version, but must be professional, polished
  and consistent.
- Fluid interaction comes first.

## D1. C++20 and Qt 6 Widgets (chosen by the owner, 2026-12-27)

Rejected: Rust with wgpu and egui (needs a graphics driver, more work for a polished
look), Python and Qt with a compiled engine (two languages, harder packaging), the
browser client in a desktop window (keeps its limits).

## D2. Two renderers, one picture

`drawOnCpu` and `GpuRenderer` take the same tile plan, scene and view. A machine without OpenGL 3.3, or whose driver itself draws on the CPU
(llvmpipe), gets the CPU renderer. The single-pixel marks are computed by the same code
for both, so both agree on the most frequent group. Pictures differ only by outlines
shifted by a pixel (0 to 4.3 % of the pixels of a view).

Large regions are not triangulated for the GPU: a region with thousands of holes kept
one core busy for over 40 s. They are filled through the stencil buffer.

## D3. Groups are read whole, when ticked

A group's polygons stay in memory, sorted by place and size, so no query runs while
panning and no overview files are needed. Polygons over 64 vertices also keep copies
simplified to half a screen pixel per zoom level. Memory is about 190 bytes per nucleus;
there is no limit yet.

## D4. Changing the renderer happens in the background

The CPU goes on drawing while the annotations are prepared for the GPU on threads of
their own, then the window switches. Uploading takes at most about 20 ms of a frame. A
busy cursor and a line in the status bar show until the first complete GPU picture.

CPU to GPU at the whole slide, every group shown, one or two runs each, same laptop:

| | before | after |
|---|---|---|
| 2.66M polygons: longest freeze | 0.42 s | 0.14 s |
| 2.66M polygons: until complete | 0.86 s | 0.75 s |
| 12.3M polygons: longest freeze | 2.6 to 2.8 s | 0.16 s |
| 12.3M polygons: until complete | 8.3 to 8.5 s | 6.1 to 6.3 s |

What draws is chosen in File > Settings (automatic, GPU, CPU) and remembered.

## D5. One slider for the image, one for the annotations

Requested by the owner. The image fades to white, the annotations (outlines, fills and
single-pixel marks) fade together, and polygons are filled or outlined only. A fill has
30 % of the strength of its outline. Only the choice of filling is remembered. An
outline that fades covers each pixel once, so it has an even colour.

Panning 2.66M polygons with both at 50 %, same laptop: 13.6 ms between frames (p95), as
at 100 %, on the CPU and the GPU. Drawing a frame takes 10 to 12 ms (p95).

## D6. Editing works as in the browser version, on the same files

`Sidecar` follows the browser version's decision D8: a layer is copied to the curation file
on its first edit, each action is one logged batch with its inverse, undo stores the
inverse, a layer can be reverted to its save point. The COMPASS file is never written.
Checked with the browser version's own Python code on copies: equal copies of a layer, each
undoes the other's edits, and the same rules for valid outlines (19,298 random polygons,
no difference with shapely).

- The polygons read stay in memory as they are. Changed objects are left out of them and
  drawn from a small set of their own, so an edit does not touch the other millions.
- What the mouse draws lies in a transparent widget over the slide, shown only when there
  is something in it. The CPU picture below is kept, not redrawn.
- Changes by other programs are looked for once a second.
- A copy takes 18 to 19 s for 2.65M objects and about 1 GB; it can be cancelled.
- "Discard edits" also restores an object that was changed and then deleted. Browser
  version 0.5.0 leaves its changed shape (fixed there after 0.5.0).
- Left out: the working-layer lock; point and line tools, until those are displayed.

Same laptop, 2.66M polygons shown, canvas about 880 x 870:

| | CPU | GPU |
|---|---|---|
| panning at -1.5, p95 between frames, nothing selected | 13.3 ms | 13.6 ms |
| the same with 40 selected and 40 changed | 13.3 ms | 13.4 ms |
| finding the object under a click, worst | 9.5 ms | 12.7 ms |
| changing one object, until stored | 1 to 3 ms | 2 to 4 ms |
| changing 40 objects | 24 ms | 23 ms |

Not measured: thousands of changed objects, a curation file on a network drive.

## D7. Origin decides how a database is edited (chosen by the owner, 2026-12-28)

A database made in Compass Studio is edited in place. One of COMPASS is never written:
its edits go to the curation file, as in D6. The mark is `cs_own` in the table `meta`,
so a file keeps its role when it is moved or renamed. The panel shows "editable" or
"read-only" beside each name.

Rejected: always a copy (two files for one's own work), always in place (COMPASS results
could be damaged), asking each time.

- Files made here have the schema of COMPASS plus the tables of the curation file, so
  saving, undo and the history work the same. New databases are named
  `<slide>.<name>.ann.sqlite`, which File > Load all annotations finds.
- "Save" is a save point; every edit is stored at once. "Save as new database" writes a
  complete file beside the target and renames it when it is finished; it never replaces
  a file.
- Deleting a layer or a group is not undone: its log entry has no inverse, and the undo
  history of that database ends there. The application asks first.
- A move between two databases creates first and deletes after, and is one step to undo.
  A moved object gets a new number.
- If the browser version was used on a database made here, its curation file is reported
  but not shown.

## D8. Points and lines

A group holds up to three sets: polygons, lines and points, drawn in this order over all
groups, and picked in the opposite order. Points have a fixed size on the screen, 9 px
or less, and become single pixels far out. Lines are two pixels wide. With transparent
annotations, lines of one group that cross are darker where they cross on the CPU, not
on the GPU. Circles and point sets are left out.

## D9. The objects list reads ids, not objects

The scan keeps 16 bytes per object (number, group, one value); names are read when a row
is seen. It filters and sorts on background threads. After an edit the list is read again
by itself if the last reading took under 0.7 s, otherwise it offers a button.

## D10. One package with its own Qt

A `.deb` with the Qt it was built with, in `/usr/lib/compass-studio-v2`, because
distributions have older versions. Rejected: AppImage (needs another tool, and FUSE on
the target), Flatpak (files outside the sandbox need permissions). Licence: MIT, as the
browser version.

## D11. One text for the user guide and the help (chosen by the owner, 2026-12-28)

The guide is Markdown in `docs/user`. GitHub shows it, and the same files are built into the
program, which shows them with Qt's text viewer: offline, and always for the version
installed. The developer guide is Markdown in `docs/developer`, for GitHub only.

Rejected: a website as well (a site generator to maintain; can be added later, as the pages
stay the same), Qt Help (a conversion step and two more libraries), separate texts (they
drift apart), help on the web (the application makes no connections).

- Qt's Markdown has no links to headings and does not fit pictures to the window; `HelpPage`
  adds both. A link to the web is copied, not opened.
- `docs_tests` compares commands, keys, options, links and help pages with the application.
  Descriptions of behaviour are not testable: they are changed together with the code.
- The pictures are made by a program from a synthetic slide, so none can show patient data.
- Measured with the CPU renderer on a synthetic slide of 7,849 objects, without a screen,
  twice before and twice after: no difference (95% of frames within 13.6 ms while panning, the
  limit of the benchmark). The help opens in 65 ms. The package grew from 30.2 to 31.4 MB. Not
  measured: the GPU renderer, a large slide, a laptop with integrated graphics.

## D12. Masks, and both conversions, in our own C++ (chosen by the owner, 2026-12-29)

The object maps of COMPASS (`docs/maps.md` there) are shown over the slide, made from a layer,
and turned into a layer, with the package alone and with the user's edits included.

Rejected: calling `compass-map` (needs COMPASS installed, and does not see the curation file), and
showing masks only. Masks as PNG or BMP stay with COMPASS.

- The rules are those of COMPASS, and so must the results be: the same pixels, polygons and label
  tables. This is a second implementation, so a change on either side needs the comparison again.
- A mask is not smoothed: a pixel has one label, at every zoom.
- Masks lie between the image and the annotations, with one slider for all of them. They are listed with
  the slide, all hidden, and only read while a label is ticked.
- A database of COMPASS is not written: its new layers go into the curation file (D6, D7). The labels are kept in
  `meta` as COMPASS does, which the browser version ignores.
- An existing mask is never replaced, as COMPASS or another window may have it open.

## Measurements, 2026-12-27

Laptop with integrated graphics (Ryzen 7 PRO 7840U, 8 cores, Radeon 780M), X11, canvas
of 1400 x 900, a slide of 53k x 111k px, every group shown with 30 % fill, files in the
disk cache, one run each. "Browser" is version 0.5.0 as recorded in its log on the same
laptop and size, headless Chromium, overviews already built.

One store of 2.66M polygons:

| | browser | CPU | GPU | CPU, 2 cores |
|---|---|---|---|---|
| store shown, whole slide, until complete | 0.6 to 0.7 s | 0.8 s | 1.3 s | 1.7 s |
| step to zoom -5, until complete | 0.4 to 0.5 s | 23 ms | 96 ms | 66 ms |
| longest pause, step to -1.5 | 74 to 79 ms | 16 ms | 16 ms | 40 ms |
| panning at -1.5, p95 between frames | 24 to 25 ms | 13.6 ms | 13.6 ms | 27 ms |
| panning at -2.5, p95 between frames | 28 to 29 ms | 13.6 ms | 13.6 ms | 28 ms |
| drawing a frame while panning, p95, all zooms | | 7 to 12 ms | 9 to 16 ms | 19 to 32 ms |

The benchmark draws at most 75 frames per second, so 13.6 ms is its ceiling. No tile was
ever missing while panning, up to 6,000 px/s at 1:1.

All 16 stores of the slide, 12.3M polygons, CPU: all read in 5.2 s, 5 GB of memory,
panning at 21 to 33 frames per second zoomed out and about 53 at 1:1.

On this laptop the GPU is no faster than the CPU with annotations shown (p50 9 against
8 ms at -1.5); with the image alone it takes 0.8 against 2.5 ms.

Not measured: a cold disk cache, larger windows, other machines (2 cores were simulated
by pinning), Wayland, high-density screens.

## Measurements, 2026-12-28

D7 to D10 against the version before them; same laptop, slide, store of 2.66M polygons
and settings, two runs each.

- CPU: no difference beyond the spread of the runs (panning 13.6 to 13.9 ms p95 before
  and after, store shown after 0.9 s both).
- GPU: the overview map and scale bar first cost up to 6 ms per frame while panning,
  because each repainted on its own. They are now drawn together with the slide, the
  map ten times a second at most, the bar only when the zoom changes. With them on, p95
  is 0 to 1.6 ms longer than with them off (18.3 against 17.1 ms at -5, the slowest).

A synthetic store of 5M points and 1M polygons on an empty image of 200,000 x 200,000 px:
shown after 2.1 s, 450 MB, panning at 13.6 ms p95 at every zoom on CPU and GPU (26 ms
on the GPU at 6,000 px/s). Objects list of the 5M points: 0.4 to 0.7 s to read, 0.2 s to
sort, a pause of up to 0.25 s when the table is filled, next object about 30 ms.

Not measured: this synthetic store with a real image, importing or exporting large
GeoJSON files, "Save as new database" of large stores, other machines.

## Measurements, 2026-12-29

D12, on the laptop of 2026-12-27.

| | layer to mask | mask to polygons | storing them |
|---|---|---|---|
| slide of 53k x 111k px, 2,602 regions | 1.5 s | 0.4 s | 0.1 s |
| empty slide of 200,000 x 200,000 px, 1M cells | 16 to 18 s | 4.9 s, 988,083 polygons | 28 s |
| the same slide, 200 regions of up to 16,000 px | 9.4 s | 2.2 s, 169 polygons | 0.1 s |

Exporting the million cells needs under 0.2 GB of its own memory. The mask of them takes 98 MB.

Compared with COMPASS: the real slide, and 40 sets of random labels and random polygons, from single pixels to 6,000 px. All
pixels, polygons and label tables were the same.

Drawing, canvas of 1400 x 900, panning:

- Without a mask, before and after, one run on the GPU and two on the CPU: 13.6 ms p95 between frames at every zoom,
  the limit of the benchmark (GPU at 6,000 px/s: 26.5 ms both). A frame takes 3.5 to 4.8 ms before and 3.7 to 5.2 ms after
  on the CPU, within the spread of the runs.
- With masks and annotations shown, on the real slide (one mask) and the large one (both masks): 13.6 ms p95 at
  every zoom on CPU and GPU, and no tile ever missing. A frame takes 4 to 5 ms on the CPU and 2 to 10 ms on the GPU, which with
  two masks needs 51 ms until the whole large slide is complete.
- Pictures of CPU and GPU differ in as many pixels with a mask as without (0.1 to 0.3 %, at annotations).

Not measured: masks of 200,000 px over a real image, conversion of more than 1.6M objects, a cold disk cache, network
drives, 2 cores, Wayland. A mask made here has not been opened in the COMPASS viewer, only read by its code.

## Open

- A memory limit for groups that are read but no longer shown.
- Smooth panning on slow machines: move the last picture and redraw annotations after.
- Outline widths and smoothing (now 1 px, not smoothed); marks at the border of two
  cells take the group of either.
- Package: tried unpacked on the machine it was built on; not installed, and not tried on
  another one or with native Wayland windows.
- GeoJSON: the format follows QuPath's documentation; not yet exchanged with QuPath itself.
