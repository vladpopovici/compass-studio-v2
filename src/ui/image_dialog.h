#pragma once
#include <QFileDialog>

namespace cs {

/// Chooses an image. A .zarr image is a folder; here it is chosen like a file:
/// opening it selects it instead of entering it.
class ImageDialog : public QFileDialog {
    Q_OBJECT
public:
    explicit ImageDialog(QWidget* parent, const QString& folder = {});
    QString chosen() const { return chosen_; }

protected:
    void accept() override;

private:
    void take(const QString& path);
    QString chosen_;
};

}  // namespace cs
