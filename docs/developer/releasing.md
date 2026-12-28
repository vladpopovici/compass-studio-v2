# Releasing

## Version

The version is in the `project` line of `CMakeLists.txt`. The About dialog shows it with `-test` added, until
that suffix is removed from `COMPASS_STUDIO_VERSION` in the same file.

## Checklist

1. All tests pass in a fresh clone.
2. [What’s new](../user/whats-new.md) has a heading for the version and its date.
3. The guide has been read against the application, page by page. Look for
   descriptions of things that work differently now; no test finds those.
4. The pictures are made again: `cmake --build build --target pictures`.
5. The benchmark shows no loss against the last release.
6. `cd build && cpack` makes the package. Install it on another machine, start it and press **F1**.
7. The file name of the package in [First steps](../user/index.md#install) is right.

## What is in the package

Everything is in `/usr/lib/compass-studio-v2`, with the Qt it was built with; the guide is inside the program.
On Wayland it runs through XWayland. Licences are in `/usr/share/doc/compass-studio-v2`. If
a library is added, add it to `packaging/THIRD_PARTY.md` and install its licence.
