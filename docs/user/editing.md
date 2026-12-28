# Drawing and editing

![The outline of a gland being changed; its vertices are shown as small squares](images/editing.png)

The tools are above the slide and in the Edit menu. Each has a key, shown when the pointer
rests on its button.

## Selecting

Choose **Select** (**V**) and click an object. **Shift+click** adds an object to the selection or
removes it. **Esc** clears the selection. Only objects of shown groups can be selected.

## Drawing

New objects go into the layer and group chosen at the right of the toolbar. Selecting an
object chooses its group, too.

| Tool | Key | How |
|---|---|---|
| Polygon | `P` | click the vertices; finish with a double-click, Enter or a click on the first vertex |
| Freehand | `D` | draw the outline with the button held down |
| Rectangle | `R` | drag from corner to corner |
| Ellipse | `C` | drag from corner to corner of its box |
| Line | `L` | click the vertices; finish with a double-click or Enter |
| Point | `X` | click |

While drawing a polygon or a line, **Backspace** removes the last vertex and **Esc** cancels.
The middle button moves the slide, and the wheel zooms, without interrupting the drawing.

A polygon may not cross itself. If it does, it is not stored. One drawn by clicks stays on the
screen, so that you can take back its last vertices.

## Changing shapes

Select one or more objects and choose **Edit shapes** (**E**). Their vertices appear as squares.

- **Move a vertex:** drag it.
- **Add a vertex:** click or drag an edge.
- **Remove a vertex:** Alt+click it.
- **Move the objects:** drag inside one of them, or Alt+drag anywhere on it. This moves all
  selected objects.

This works for up to 50 selected objects at a time.

## Properties

The panel at the right shows the selected objects: layer, group, position, area,
perimeter or length, and attributes.

- **Change the group** with the list; it offers the groups of the same layer.
- **Change an attribute** by typing a new number and pressing Enter; the cross beside it removes it.
- **Add an attribute** with the last line: a name, a number, then Enter or the plus sign.

With several objects selected, the part at the top changes the group or an attribute of all of
them. The panel lists the first 50.

The attributes "area" and the like come from COMPASS and do not change when you change a shape.
The area and perimeter in the upper part are always those of the present shape.

## Copy or move

**Annotations > Copy or move selected to…** (Ctrl+M) sends the selected objects to a group of
any layer in any open database. Names and attributes go along. Moving to another layer
gives the objects new numbers.

## Delete

**Del** deletes the selected objects.

## Undo and redo

**Ctrl+Z** undoes the last edit, **Ctrl+Shift+Z** or **Ctrl+Y** repeats it. The history is stored with
the annotations, so you can undo edits also after a restart. It has your own edits
only, not those that somebody else made in the same file.

**Edit > Discard changes since opening…** undoes in one step everything you did since you opened
the slide.

Two things cannot be undone: deleting a layer and deleting a group.
