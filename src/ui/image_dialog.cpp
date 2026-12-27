#include "ui/image_dialog.h"

namespace cs {

ImageDialog::ImageDialog(QWidget* parent, const QString& folder) : QFileDialog(parent, tr("Open image"), folder) {
    setOption(DontUseNativeDialog);  // those enter the folder
    setOption(ShowDirsOnly);
    setFileMode(Directory);
    setLabelText(LookIn, tr("Folder:"));
    setLabelText(FileName, tr("Image:"));
    setLabelText(Accept, tr("Open"));
    connect(this, &QFileDialog::directoryEntered, this, [this](const QString& path) {
        if (path.endsWith(".zarr")) take(path);
    });
}

void ImageDialog::accept() {
    const auto selected = selectedFiles();
    if (selected.isEmpty()) return;
    if (selected.first().endsWith(".zarr")) take(selected.first());
    else setDirectory(selected.first());
}

void ImageDialog::take(const QString& path) {
    chosen_ = path;
    done(Accepted);
}

}  // namespace cs
