#include "ui/annotation_panel.h"

#include <QHeaderView>
#include <QLocale>
#include <QPainter>
#include <algorithm>
#include <exception>

namespace cs {
namespace {

constexpr int kKey = Qt::UserRole;

// Distinct also with the common colour-vision deficiencies (Okabe and Ito), then lighter variants.
constexpr QRgb kPalette[] = {0xffe69f00, 0xff56b4e9, 0xff009e73, 0xfff0e442, 0xff0072b2, 0xffd55e00, 0xffcc79a7,
                             0xff8dd3c7, 0xffbebada, 0xfffb8072, 0xffb3de69, 0xfffccde5};

QIcon swatch(const QColor& color) {
    QPixmap p(24, 24);
    p.fill(Qt::transparent);
    QPainter painter(&p);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(4, 4, 16, 16), 4, 4);
    return p;
}

}  // namespace

AnnotationPanel::AnnotationPanel(QWidget* parent) : QTreeWidget(parent) {
    setColumnCount(2);
    setHeaderHidden(true);
    header()->setStretchLastSection(false);
    header()->setSectionResizeMode(0, QHeaderView::Stretch);
    header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    setUniformRowHeights(true);
    workers_.setMaxThreadCount(2);
    connect(this, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (column == 0) changed(item);
    });
}

AnnotationPanel::~AnnotationPanel() {
    workers_.clear();
    workers_.waitForDone();
}

bool AnnotationPanel::addStore(std::shared_ptr<const AnnotationStore> store, const QString& name) {
    for (const auto& [key, g] : groups_)
        if (g.store->path() == store->path()) return false;
    const QSignalBlocker quiet(this);
    auto* top = new QTreeWidgetItem(this, {name});
    top->setToolTip(0, QString::fromStdString(store->path().string()));
    std::map<int64_t, int> keyOf;
    for (const auto& layer : store->layers()) {
        auto* parent = new QTreeWidgetItem(top, {QString::fromStdString(layer.name)});
        parent->setFlags(parent->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
        int n = 0;
        for (const auto& group : layer.groups) {
            const int key = nextKey_++;
            const QColor color(kPalette[size_t(n++) % std::size(kPalette)]);
            auto* item = new QTreeWidgetItem(parent, {QString::fromStdString(group.name)});
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(0, Qt::Unchecked);
            item->setIcon(0, swatch(color));
            item->setData(0, kKey, key);
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            item->setForeground(1, palette().placeholderText());
            groups_[key] = {store, group.id, color, nullptr, false};
            items_[key] = item;
            keyOf[group.id] = key;
        }
        parent->setExpanded(true);
        if (layer.groups.empty()) parent->setCheckState(0, Qt::Unchecked);
    }
    top->setExpanded(true);
    workers_.start([this, store, keyOf] {
        std::vector<std::pair<int64_t, int64_t>> counts;
        try {
            counts = store->countObjects();
        } catch (const std::exception& e) {
            qWarning("%s", e.what());
        }
        QMetaObject::invokeMethod(this, [this, keyOf, counts] {
            const QSignalBlocker quiet(this);
            for (const auto& [id, n] : counts)
                if (const auto k = keyOf.find(id); k != keyOf.end())
                    if (const auto item = items_.find(k->second); item != items_.end()) item->second->setText(1, QLocale().toString(qlonglong(n)));
        });
    });
    return true;
}

void AnnotationPanel::clearStores() {
    {
        const QSignalBlocker quiet(this);
        workers_.clear();
        groups_.clear();
        items_.clear();
        clear();
    }
    publish();
}

void AnnotationPanel::showAll(bool on) {
    {
        const QSignalBlocker quiet(this);
        for (auto& [key, item] : items_) item->setCheckState(0, on ? Qt::Checked : Qt::Unchecked);
    }
    viewport()->update();
    if (on)
        for (auto& [key, g] : groups_) load(key);
    publish();
}

void AnnotationPanel::changed(QTreeWidgetItem* item) {
    const QVariant key = item->data(0, kKey);
    if (!key.isValid()) return;  // a layer: its groups report themselves
    if (item->checkState(0) == Qt::Checked) load(key.toInt());
    publish();
}

void AnnotationPanel::load(int key) {
    Group& g = groups_.at(key);
    if (g.requested) return;
    g.requested = true;
    workers_.start([this, key, store = g.store, id = g.id] {
        PolygonSetPtr set;
        QString error;
        try {
            set = store->loadPolygons(id);
            if (forGpu_) set->triangles();
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(this, [this, key, set, error] {
            const auto it = groups_.find(key);
            if (it == groups_.end()) return;  // closed meanwhile
            it->second.polygons = set;
            if (!set) {
                it->second.requested = false;
                emit message(error);
            } else if (forGpu_) {
                prepare(key);  // when the GPU was chosen while it was being read
            }
            publish();
        });
    });
}

void AnnotationPanel::prepare(int key) {
    Group& g = groups_.at(key);
    if (!g.polygons || g.polygons->hasTriangles() || g.preparing) return;
    g.preparing = true;
    // groups shown come first
    workers_.start([this, key, set = g.polygons] {
        if (forGpu_) set->triangles();
        QMetaObject::invokeMethod(this, [this, key] {
            const auto it = groups_.find(key);
            if (it == groups_.end()) return;
            it->second.preparing = false;
            if (forGpu_) prepare(key);  // chosen again meanwhile
            publish();
        });
    }, items_.at(key)->checkState(0) == Qt::Checked ? 1 : 0);
}

void AnnotationPanel::prepareForGpu(bool on) {
    forGpu_ = on;
    announced_ = !on;
    if (on)
        for (auto& [key, g] : groups_) prepare(key);
    publish();
}

void AnnotationPanel::setDrawnByGpu(bool on) {
    drawnByGpu_ = on;
    publish();
}

bool AnnotationPanel::busy() const {
    return std::any_of(groups_.begin(), groups_.end(), [](const auto& e) {
        return (e.second.requested && !e.second.polygons) || e.second.preparing;
    });
}

void AnnotationPanel::publish() {
    std::vector<GroupLayer> out;
    bool allReady = true;
    for (const auto& [key, g] : groups_)
        if (g.polygons && items_.at(key)->checkState(0) == Qt::Checked) {
            const bool ready = g.polygons->hasTriangles();
            allReady &= ready;
            if (ready || !drawnByGpu_) out.push_back({g.polygons, g.color.rgb(), 0.3f});
        }
    emit groupsChanged(std::move(out));
    if (!announced_ && allReady) {
        announced_ = true;
        emit preparedForGpu();
    }
    if (busy() != wasBusy_) emit busyChanged(wasBusy_ = !wasBusy_);
}

}  // namespace cs
