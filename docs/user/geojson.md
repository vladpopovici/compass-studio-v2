# Exchange with QuPath

Compass Studio reads and writes GeoJSON in the format of QuPath. A class in QuPath is a group
here, and measurements are attributes.

This follows QuPath's documentation. It has not been tried with QuPath itself yet, so check the
result the first time, and [report](problems.md#report-a-problem) what does not fit.

## Export

**Annotations > Export as GeoJSON…** writes all layers of a database to one file, with the
edits. To export one layer, right-click it and choose **Export layer as GeoJSON…**. Hidden
groups are exported, too.

Layer names are not in the file, only groups.

## Import

**Annotations > Import GeoJSON…** makes a new layer in the chosen database, named after the file. In
a read-only database, the layer goes into the second file described under
[Editable and read-only](annotations.md#editable-and-read-only).

- Objects without a class go into a group "Unclassified".
- Shapes of several parts become several objects.
- Shapes that are not valid, such as outlines that cross themselves, are left out. A message says
  how many, and why the first one was.

Coordinates must be in pixels of the full-size image, as QuPath writes them.

## What is left out

Circles and point sets of COMPASS are neither shown nor exported.
