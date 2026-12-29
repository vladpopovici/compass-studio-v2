#pragma once
#include <QTreeWidget>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "image/label_map.h"
#include "ui/canvas.h"

namespace cs {

/// The Masks panel: the masks of the slide with their labels, all unticked at first. A mask is
/// read only while one of its labels is ticked.
class MaskPanel : public QTreeWidget {
    Q_OBJECT
public:
    explicit MaskPanel(QWidget* parent = nullptr);

    struct Mask {
        int key;
        QString name;
        std::shared_ptr<const LabelMap> map;
    };
    /// Returns its key, or -1 when it is already there.
    int add(std::shared_ptr<const LabelMap> map, const QString& name);
    void close(int key);
    void clearMasks();
    void showAll(bool on);
    void show(int key, bool on);

    std::vector<Mask> masks() const;
    /// Of the current row, else the only one there is.
    std::optional<Mask> current() const;

signals:
    void shownChanged(std::vector<cs::Canvas::Mask> masks);  // to draw, in order
    void listChanged();
    void convertRequested(int key);

private:
    struct Entry {
        Mask mask;
        QTreeWidgetItem* item;
    };
    int keyOf(const QTreeWidgetItem* item) const;
    void contextMenu(const QPoint& at);
    void publish();

    std::map<int, Entry> entries_;
    int nextKey_ = 0;
};

}  // namespace cs
