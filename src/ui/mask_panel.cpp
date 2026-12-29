#include "ui/mask_panel.h"

#include <QHeaderView>
#include <QMenu>

#include "ui/icons.h"

namespace cs {
namespace {

constexpr int kLabel = Qt::UserRole;

}  // namespace

MaskPanel::MaskPanel(QWidget* parent) : QTreeWidget(parent) {
    setColumnCount(1);
    setHeaderHidden(true);
    setUniformRowHeights(true);
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, &MaskPanel::contextMenu);
    connect(this, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item) {
        if (item->parent()) publish();  // a mask: its labels report themselves
    });
    connect(this, &QTreeWidget::currentItemChanged, this, &MaskPanel::listChanged);
}

int MaskPanel::add(std::shared_ptr<const LabelMap> map, const QString& name) {
    for (const auto& [key, e] : entries_)
        if (e.mask.map->path() == map->path()) return -1;
    const int key = nextKey_++;
    {
        const QSignalBlocker quiet(this);
        auto* top = new QTreeWidgetItem(this, {tr("%1 (mask)").arg(name)});
        top->setToolTip(0, QString::fromStdString(map->path().string()));
        top->setFlags(top->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
        for (const auto& [value, label] : map->labels()) {
            auto* item = new QTreeWidgetItem(top, {QString::fromStdString(label.name)});
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(0, Qt::Unchecked);
            item->setIcon(0, swatch(QColor::fromRgb(label.color)));
            item->setToolTip(0, tr("Label %1").arg(value));
            item->setData(0, kLabel, value);
        }
        if (map->labels().empty()) top->setCheckState(0, Qt::Unchecked);
        top->setExpanded(map->labels().size() <= 20);
        entries_[key] = {{key, name, std::move(map)}, top};
    }
    emit listChanged();
    return key;
}

void MaskPanel::close(int key) {
    {
        const QSignalBlocker quiet(this);
        delete entries_.at(key).item;
        entries_.erase(key);
    }
    publish();
    emit listChanged();
}

void MaskPanel::clearMasks() {
    {
        const QSignalBlocker quiet(this);
        entries_.clear();
        clear();
    }
    publish();
    emit listChanged();
}

void MaskPanel::show(int key, bool on) {
    {
        const QSignalBlocker quiet(this);
        auto* top = entries_.at(key).item;
        for (int i = 0; i < top->childCount(); ++i) top->child(i)->setCheckState(0, on ? Qt::Checked : Qt::Unchecked);
    }
    viewport()->update();
    publish();
}

void MaskPanel::showAll(bool on) {
    for (const auto& m : masks()) show(m.key, on);
}

std::vector<MaskPanel::Mask> MaskPanel::masks() const {
    std::vector<Mask> out;
    for (const auto& [key, e] : entries_) out.push_back(e.mask);
    return out;
}

int MaskPanel::keyOf(const QTreeWidgetItem* item) const {
    while (item && item->parent()) item = item->parent();
    for (const auto& [key, e] : entries_)
        if (item && e.item == item) return key;
    return -1;
}

std::optional<MaskPanel::Mask> MaskPanel::current() const {
    if (const int key = keyOf(currentItem()); key >= 0) return entries_.at(key).mask;
    return entries_.size() == 1 ? std::optional(entries_.begin()->second.mask) : std::nullopt;
}

void MaskPanel::contextMenu(const QPoint& at) {
    const int key = keyOf(itemAt(at));
    if (key < 0) return;
    QMenu menu(this);
    menu.addAction(tr("Convert to annotations…"), this, [=, this] { emit convertRequested(key); });
    menu.addSeparator();
    menu.addAction(tr("Close mask"), this, [=, this] { close(key); });
    menu.exec(viewport()->mapToGlobal(at));
}

void MaskPanel::publish() {
    std::vector<Canvas::Mask> out;
    for (const auto& [key, e] : entries_) {
        MaskColors colors{};
        bool any = false;
        for (int i = 0; i < e.item->childCount(); ++i) {
            const auto* item = e.item->child(i);
            if (item->checkState(0) != Qt::Checked) continue;
            const int value = item->data(0, kLabel).toInt();
            colors[size_t(value)] = 0xff000000u | e.mask.map->label(value).color;
            any = true;
        }
        if (any) out.push_back({e.mask.map->pyramid(), std::make_shared<const MaskColors>(colors)});
    }
    emit shownChanged(std::move(out));
}

}  // namespace cs
