# Annotations and databases

![The Annotations panel with an editable and a read-only database](images/annotations.png)

## How annotations are organised

- A **database** is one file whose name ends in `.ann.sqlite`. A slide can have several.
- A **layer** is a set of objects that belong together, for example all nuclei.
- A **group** is a class within a layer, for example "epithelial". Each has a colour.
- An **object** is a polygon, a line or a point, and belongs to one layer.

An object can have a name and **attributes**, which are numbers with a name such as "area".

## Open annotations

**File > Load all annotations…** (Ctrl+L) adds every database of the slide in a folder.
They are recognised by name: `slide.ann.sqlite` or `slide.something.ann.sqlite` for
`slide.zarr`. **File > Open annotation…** (Ctrl+Shift+O) adds a single file with any name.

## Show and hide

All groups are hidden at first. Tick a group, or a layer for all of its groups. The number
beside a group is its number of objects. **Annotations > Show all** and **Hide all** (**H**)
act on everything.

A group is read into memory when it is first shown. Large ones take a moment; a bar at the
bottom of the window shows that work is going on.

## Editable and read-only

The panel says beside each database what happens when you edit it:

- **editable:** the database was made in Compass Studio. Edits change its file.
- **read-only:** the database comes from COMPASS. Its file is **never** changed.

You can still edit the annotations of a read-only database. The first change to a layer asks
whether to make an editable copy of it. The copy goes to a second file in the same
folder, named after the database and ending in `.curation.sqlite`, and takes the place
of the layer in the panel. Next time, both are opened together. Keep the two files
together if you move them.

Copying takes time and space for large layers: about 20 seconds and 1 GB for 2.6 million
nuclei. You can cancel it.

The browser version of Compass Studio uses the same second file, and both can have it open
at once.

## Making a database

**Annotations > New database…** (Ctrl+N) needs an open slide. It asks for:

- **Name:** the file becomes `slide.name.ann.sqlite`, so that "Load all annotations" finds it.
- **Folder:** where the file goes. An existing file is never replaced.
- **First layer** and **Its groups:** group names are separated by commas. You can add
  more later.

## Layers and groups

**Annotations > New layer…** and **New group…** add to what is there. Right-click a database,
layer or group in the panel for the commands that act on it: rename, delete, export, and
"Draw new objects in this group".

**Deleting a layer or a group cannot be undone.** It also ends the undo history of that
database, so earlier edits can no longer be undone either. The application asks first.

"Delete the editable copy" on a layer of a read-only database discards all edits in it and
shows the layer again as COMPASS made it.

## Save and revert

Every edit is in the file as soon as you make it. If the computer stops, nothing is lost.
Saving therefore means something else here: it sets a point that you can go back to.

- **Save database** (Ctrl+S) makes the present state the save point.
- **Revert to saved…** goes back to the last save point, or to the beginning if there is
  none. This includes edits made by others. **Redo** brings them back.
- **Save as new database…** (Ctrl+Shift+S) writes all layers with their edits to a new file,
  which is editable. The present one stays as it is. Use this to turn a
  read-only database with its edits into one file of your own.
- **Close database** (Ctrl+W) removes it from the window. The file stays.

A layer with edits since its save point shows their number. Right-click it to save or
discard the edits of this layer alone.

These commands act on the database chosen in the panel. With several databases open, the
menu names it.
