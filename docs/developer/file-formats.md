# File formats

What this application reads and writes. COMPASS defines the image and the annotation schema.
Never write to a file of COMPASS.

## Images

A plain folder, `name.zarr`, in Zarr version 3:

- `zarr.json` of the folder has the attributes `level_count` and, optionally, `base_mpp`
  (micrometres per pixel of level 0).
- The folders `0`, `1`, … are the levels. Level *n* is 2ⁿ times smaller than level 0.
- Each level is an array of height × width × 3, `uint8`, with regular chunks and
  the codec `sharding_indexed`. The inner chunks, usually 512 × 512, are the tiles.
- Tiles are compressed with Blosc. The shard index has a CRC-32C and stands at the end or the start.
- A missing shard or tile has the fill value.

Anything else is refused with a message. `parseLevel` in `src/image/zarr_pyramid.cpp` has all
conditions.

## Masks

`slide.something.map.zarr`, the object maps of COMPASS (`docs/maps.md` there), read and written by
`src/image/label_map.cpp`. Like an image, but:

- Each level is an array of height × width, `uint8`: one label per pixel, 0 for background. Level *n* takes
  every 2ⁿ-th pixel of level 0; labels are never averaged.
- The attribute `label_map` holds `version` 1, `labels` (`{"1": {"name": …, "color": "#rrggbb"}}`) and
  `source`, which says what the mask was made from.
- We write shards of 4096 px with tiles of 512 px and leave out those that are background only.

A new mask is written to `.name.partial` and renamed at the end.

The conversions follow the rules of COMPASS and must give the same pixels and polygons. If you change one,
compare again.

## Annotation databases

SQLite, `slide.ann.sqlite` or `slide.something.ann.sqlite`, schema version 1 of COMPASS:

| Table | Contents |
|---|---|
| `meta` | keys and values: `schema_version`, `image_width`, `image_height` and others |
| `layers`, `groups` | names; a group belongs to a layer |
| `objects` | number, type, name, geometry as WKB, bounding box |
| `object_groups` | which group an object is in; only groups of one layer |
| `objects_rtree` | R-tree over the bounding boxes, kept by triggers |
| `scalar_attributes`, `object_scalar_sparse` | names of attributes; per object, their numbers as `uint32` and values as `float32` |

A layer made from a mask has its labels in `meta`, under `label_table:` and the name of the layer, as COMPASS does:
the exported mask then has the same numbers and colours.

Coordinates are level-0 pixels. The type is 1 for a point, 3 for a line and 4 for a polygon; others are
skipped. WKB is little-endian, and rings are closed.

## The curation file

`slide.something.curation.sqlite` beside a database of COMPASS holds the editable copies of its layers and
new layers. It has the schema above and these tables:

| Table | Contents |
|---|---|
| `cs_state` | the revision, which grows with every edit |
| `cs_oplog` | the log: revision, time, who, operations, and their inverse, as JSON |
| `cs_forks` | which layer a copy was made from |
| `cs_saves` | the save point of each layer |

**The browser version uses the same file, and both can have it open at once.** Do not change its format
on one side alone. The format is that of the browser version's decision D8; `src/annot/sidecar.h`
lists the operations.

New objects are numbered from 2⁴⁰ on; copies keep the numbers they had.

## Databases made here

The schema of COMPASS with the `cs_` tables in the same file, and `cs_own` = 1 in `meta`. That mark, not
the name of the file, makes a database editable. COMPASS can read them.

## GeoJSON

A FeatureCollection as QuPath's documentation describes it. A group is the `classification`,
attributes are `measurements`. Coordinates are level-0 pixels.
