# Masks

A mask gives every pixel of a slide a label, such as "tumour" or "stroma", or none. COMPASS
calls it an object map. Compass Studio shows masks over the slide, makes a mask of a layer of
annotations, and makes annotations of a mask.

A mask is a folder, `slide.something.map.zarr`. Do not change the files in it.

![A mask with two labels over the slide, and its rows in the Masks panel at the left](images/masks.png)

## Show a mask

The masks beside a slide are listed in the Masks panel as soon as you open the slide. Add one from
another folder with **File > Open mask…**. It must be of the same size as the slide.

All labels are hidden at first. Tick a label to show it, or the mask to show all of its labels.
Masks lie over the slide and under the annotations. If several are shown, the lower one in the list lies
on top.

The **Masks** slider in the Display panel makes them stronger or fainter.

To take a mask off the list, right-click it and choose **Close mask**. The files stay.

## Export a layer as a mask

Right-click a layer in the Annotations panel and choose **Export layer as mask…**, or choose
**Annotations > Export layer as mask…** for the layer you are using. Your edits are included.

- Every group becomes a label with its name and colour. Hidden groups are exported, too. A mask has room
  for 255 labels.
- A pixel belongs to a polygon if its centre lies inside.
- A pixel can have only one label. Where groups overlap, the later one in the list wins, and a message
  says how many pixels that were.
- Points and lines have no area and are left out. The message says how many.

The new mask is added to the Masks panel. It is stored beside the slide if you may write
there, where it is found again the next time. An existing mask is never replaced.

## Convert a mask to annotations

Right-click the mask and choose **Convert to annotations…**, or choose **Annotations > Convert mask
to annotations…**. Then choose the name of the new layer and the database it goes into, or **New
database…**. In a read-only database, the layer goes into the second file described under
[Editable and read-only](annotations.md#editable-and-read-only).

- Every label becomes a group with its name and colour, also labels that are not ticked.
- Every connected region becomes one polygon, with holes where there are some. Pixels that only touch at a
  corner are not connected.
- Outlines follow the edges of the pixels exactly, so they look like stairs when you zoom in. Exporting
  the layer gives the same mask again.

Objects that touched or overlapped in one group are one region in a mask, and come back as one polygon.
Names and attributes of objects are not in a mask.

## Pictures as masks

Masks in PNG or BMP files are converted with COMPASS, not here.
