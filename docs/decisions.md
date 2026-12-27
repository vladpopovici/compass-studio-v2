# compass-studio v2: decision log

The native version. The browser version keeps its own log; a decision there does not
bind this one. First entry 2026-12-27.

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
by pinning), Wayland, high-density screens, editing.

## Open

- A memory limit for groups that are read but no longer shown.
- Smooth panning on slow machines: move the last picture and redraw annotations after.
- Outline widths and smoothing (now 1 px, not smoothed); marks at the border of two
  cells take the group of either.
- Reading the browser version's `.curation.sqlite` files, and editing.
- Packaging.
