# First steps

Compass Studio shows whole-slide images made by COMPASS together with their annotations,
and lets you change the annotations or draw your own. Slides of 200,000 × 200,000 px and
millions of annotated objects are fine. Everything stays on your computer: the application
makes no network connections.

![The main window with a slide, the annotations at the left, the properties of the selected object and the list of objects at the right](images/window.png)

*The slides in this guide are computer-generated, not patient data.*

This guide is also in the application: **Help > User guide**. **F1** opens the page about
the panel, tool or dialog you are using.

## Install

Compass Studio runs on Linux. It needs no graphics card, but uses one if there is one.

There is no download yet. The
[developer guide](https://github.com/vladpopovici/compass-studio-v2/blob/main/docs/developer/building.md)
explains how to make the package `compass-studio-v2_2.0.0_amd64.deb`. It is installed with
`sudo apt install ./compass-studio-v2_2.0.0_amd64.deb`, and Compass Studio is then among
your applications.

## A first session

1. **Open a slide.** Choose **File > Open…** and select a folder whose name ends in `.zarr`.
   Such a folder is one image; do not change the files in it.
2. **Look around.** Drag to move the slide, turn the mouse wheel to zoom. Press **0** to
   see the whole slide again.
3. **Load the annotations.** Choose **File > Load all annotations…**. The folder offered is
   usually the right one: beside the image, or `annot` next to the image's folder.
4. **Show some.** The groups are listed in the panel at the left, all hidden at first. Tick
   a group to show it.
5. **Look at an object.** Click one. Its group, size and attributes appear at the right.
6. **Make your own annotations.** Choose **Annotations > New database…**, give it a name and
   a few groups, and draw with the tools above the slide.

Nothing needs saving in the end: every edit is stored at once.

## Where to read on

- [Looking at a slide](viewing.md): moving, zooming, display, measuring
- [Annotations and databases](annotations.md): what is shown, what can be edited, and where edits are stored
- [Drawing and editing](editing.md): the tools, properties, undo
- [The objects list](objects.md): find objects and go through them one by one
- [Masks](masks.md): show them, make them from annotations and the other way round
- [Exchange with QuPath](geojson.md): GeoJSON import and export
- [Commands and keys](reference.md): all of them, with settings and the command line
- [Problems](problems.md): messages, limits, how to report something
- [What’s new](whats-new.md)
