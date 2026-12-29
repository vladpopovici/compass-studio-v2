# Commands and keys

Keys with a single letter work while you are not typing in a field.

## File menu

| Command | Key | |
|---|---|---|
| Open… | `Ctrl+O` | open a slide |
| Open annotation… | `Ctrl+Shift+O` | add one database |
| Load all annotations… | `Ctrl+L` | add all databases of the slide in a folder |
| Open mask… | | add one [mask](masks.md) of the slide |
| Settings… | `Ctrl+,` | see [Settings](#settings) |
| Quit | `Ctrl+Q` | |

## Edit menu

| Command | Key | |
|---|---|---|
| Undo | `Ctrl+Z` | also after a restart |
| Redo | `Ctrl+Shift+Z` `Ctrl+Y` | |
| Delete selected | `Del` `Backspace` | while drawing by clicks: remove the last vertex |
| Clear selection | `Esc` | while drawing: cancel; also clears a measurement |
| Select | `V` | |
| Edit shapes | `E` | |
| Polygon | `P` | |
| Freehand | `D` | |
| Rectangle | `R` | |
| Ellipse | `C` | |
| Line | `L` | |
| Point | `X` | |
| Measure distance | `M` | nothing is stored |
| Discard changes since opening… | | undo all you did since the slide was opened |

## View menu

| Command | Key | |
|---|---|---|
| Fit | `0` | show the whole slide |
| Actual pixels | `1` | one image pixel on one screen pixel |
| Zoom in | `+` | |
| Zoom out | `-` | |
| Fill polygons | `O` | off: outlines only |
| Overview map | `N` | |
| Scale bar | | |
| Annotations panel | `[` | |
| Masks panel | | |
| Display panel | | |
| Properties panel | `]` | |
| Objects list | `B` | |
| Editing tools | | the toolbar |

## Annotations menu

| Command | Key | |
|---|---|---|
| New database… | `Ctrl+N` | |
| Save database | `Ctrl+S` | set the point that "Revert to saved" goes back to |
| Revert to saved… | | |
| Save as new database… | `Ctrl+Shift+S` | |
| Close database | `Ctrl+W` | |
| New layer… | | |
| New group… | | |
| Copy or move selected to… | `Ctrl+M` | |
| Import GeoJSON… | | |
| Export as GeoJSON… | | |
| Export layer as mask… | | see [Masks](masks.md#export-a-layer-as-a-mask) |
| Convert mask to annotations… | | |
| Next object of the list | `F3` | |
| Previous object of the list | `Shift+F3` | |
| Show all | | |
| Hide all | `H` | |

## Help menu

| Command | Key | |
|---|---|---|
| User guide | | this guide |
| Help on what is in use | `F1` | the page about the panel, tool or dialog in use |
| Commands and keys | | this page |
| What’s new | | |

**About**, beside the Help menu, shows the version and what draws.

## Mouse

| On the slide | |
|---|---|
| drag | move the slide, or use the chosen tool |
| drag with the middle button | move the slide with any tool |
| wheel | zoom around the pointer |
| click | select, or place a vertex or point |
| Shift+click | add to the selection or remove from it |
| Alt+click a vertex | remove it, with Edit shapes |
| Alt+drag an object | move the selected objects, with Edit shapes |
| double-click, or Enter | finish a polygon or line |

In the Annotations panel, right-click a database, layer or group for its commands; in the
Masks panel, a mask.

## Settings

**File > Settings…** chooses what draws the slide:

- **Automatic** uses the graphics card if there is a usable one, otherwise the processor.
- **Graphics card (GPU)** and **Processor (CPU)** fix the choice.

Both draw the same picture. The change needs no restart.

## Command line

    compass-studio-v2 [SLIDE.zarr [DATABASE.ann.sqlite ...] [MASK.map.zarr ...]]

| Option | |
|---|---|
| `--all-annotations` | also add the databases of the slide, from its folder or `annot` next to that |
| `--renderer NAME` | `cpu`, `gpu` or `auto`, for this time only, instead of the setting |
| `--threads N` | processor threads for drawing |
| `--bench` | play fixed views, print times and quit; for developers |
| `--shots FOLDER` | with `--bench`: save a picture of each view |
| `--help` | list the options |
| `--version` | print the version |
