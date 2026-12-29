# Problems

## The slide does not open

- **"no readable zarr.json":** the folder is not an image, or files are missing. Select the
  folder ending in `.zarr` itself, not one inside it.
- **"only 8-bit RGB images can be shown for now":** multichannel images are not supported yet.
- **"this is a mask, not a slide":** open its slide first, then the mask with **File > Open mask…**.
- **"unsupported image":** the image is stored in another way than COMPASS does it.

## No annotations are found

"Load all annotations" goes by names: for `slide.zarr` they must be `slide.ann.sqlite` or
`slide.something.ann.sqlite`. Use **File > Open annotation…** for a file with another name.

If annotations are loaded but nothing shows, tick their groups in the panel at the left. If they
are ticked, look at the Annotations slider in the Display panel.

## "was made for an image of … px"

The database belongs to an image of another size. If you open it anyway, the objects will
probably lie in the wrong places.

## An edit is not stored

- **"the outline crosses or touches itself":** move or remove the vertices where it crosses.
- **"“…” could not be copied":** often there is no permission to write in the folder of the
  annotations, or the disk is full. **Save as new database…** can write to another folder.

## Drawing is slow or looks wrong

The lower right corner of the window says whether the GPU or the CPU draws. Try the other one in
**File > Settings…**. On a laptop with integrated graphics, both are about equally fast.

Hide groups that you do not need. Twelve million polygons at a time are the most that
has been tried, and needed 5 GB of memory. Groups that you hide again stay in
memory until you close the database or open another slide.

## Known limits

- Images: 8-bit RGB only, no multichannel images. Masks: up to 255 labels.
- Circles and point sets are not shown.
- Not tested: annotations and masks on a network drive, high-density screens, exchange with QuPath itself.

## Report a problem

Open an issue at
[github.com/vladpopovici/compass-studio-v2/issues](https://github.com/vladpopovici/compass-studio-v2/issues).
Say what you did, what you expected and what happened. Add the details from **About > Copy**.

Issues are public. Do not attach slides or pictures of them, and check that names of files or
patients are not in what you paste.
