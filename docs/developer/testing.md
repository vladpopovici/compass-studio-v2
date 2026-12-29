# Testing

    ctest --test-dir build --output-on-failure -j

| Program | What it tests |
|---|---|
| `core_tests` | databases, editing, geometry, GeoJSON, masks and the CPU renderer, without a window |
| `ui_tests` | the window: clicks, keys, dialogs, what is stored |
| `docs_tests` | whether the guides match the application |

They run without a screen and make their own small slides in temporary folders. To run one
test of the last two, name it: `QT_QPA_PLATFORM=offscreen build/ui_tests propertiesAreEdited`.

Nothing runs by itself on GitHub: run the tests before you push.

## The guides

`docs_tests` compares:

- the commands and keys of all menus with the tables in the [reference](../user/reference.md), both ways
- the command-line options, both ways
- links, headings and pictures of all documents
- the pages that panels and dialogs name for **F1**

It does not see commands that are only in right-click menus, and cannot judge whether a description is true.

## Pictures

    cmake --build build --target pictures

makes the pictures in `docs/user/images` again, from a computer-generated slide with invented annotations.
Do this after a visible change to the window, and look at them before you commit. The slide is
drawn by `tools/make_pictures.cpp`. `docs/screenshot.png` in the README is not among them.

## Speed

    build/compass-studio-v2 SLIDE.zarr --all-annotations --renderer cpu --bench

plays fixed views, shows every group and prints one JSON object per line. `--renderer gpu` does the same on the
graphics card, and `--shots FOLDER` saves a picture of each view. With a mask on the command line, the steps
`masks-…` show it with everything else.

- `complete_ms`: time until nothing is missing in the picture
- `interval_ms`: time between frames while panning. The `p95` is what matters. The benchmark draws at most 75
  frames per second, so about 13.5 is the best possible.
- `frame_ms`: time to draw one frame

To compare two versions, use the same machine, slide, window and power settings, run each at
least twice, and close other programs. Write the result into the [decision log](../decisions.md), with what was not
measured. The target is a laptop with integrated graphics.
