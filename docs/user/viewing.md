# Looking at a slide

## Open a slide

**File > Open…** (Ctrl+O) asks for a folder whose name ends in `.zarr`. Opening another
slide closes the present one with its annotations.

Compass Studio reads 8-bit colour (RGB) images. Multichannel images and label maps are
refused for now.

## Move and zoom

- **Move:** drag with the left button. The middle button always moves the slide, also while
  a drawing tool is chosen.
- **Zoom:** turn the mouse wheel; the place under the pointer stays where it is. Three
  notches double or halve the size. The keys **+** and **-** do the same in larger steps.
- **Whole slide:** **0**. **One image pixel on one screen pixel:** **1**.

The line at the bottom shows the position of the pointer in pixels and micrometres, the zoom,
and whether the processor (CPU) or the graphics card (GPU) draws. At 100 %, one image
pixel covers one screen pixel.

Parts of the slide that are still being read look blurred for a moment.

## Overview map and scale bar

The small map at the lower right shows the whole slide and, as a frame, the part in view.
Click or drag in it to go somewhere else. **N** hides and shows it.

The scale bar at the lower left is in micrometres or millimetres, or in pixels if
the image does not say how large a pixel is. **View > Scale bar** hides and shows it.

## Display

The Display panel at the lower left has three sliders. **Image** fades the slide to white,
**Masks** fades the [masks](masks.md), and **Annotations** fades the outlines and fills. **Fill polygons** (**O**) switches between
filled polygons and outlines only.

With outlines only, an object is selected by clicking its outline, not its inside.

Small objects are drawn as single pixels when you zoom out. Each such pixel has the colour
of the group that is most frequent there.

## Measuring

![A distance measured across a gland](images/measuring.png)

Press **M** and drag from one place to another. The length is in micrometres or
millimetres, or in pixels if the size of a pixel is not known. Nothing is stored; **Esc**
or a click clears it. Press **V** to go back to selecting.

## Panels

The panels can be moved, taken out of the window and closed. The View menu brings them
back; **[**, **]** and **B** show and hide annotations, properties and the objects list.
