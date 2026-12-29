#include "ui/annotation_panel.h"

#include <QHeaderView>
#include <QLocale>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <unordered_set>

#include "ui/icons.h"

namespace cs {
namespace {

constexpr int kKey = Qt::UserRole;

// Distinct also with the common colour-vision deficiencies (Okabe and Ito), then lighter variants.
constexpr QRgb kPalette[] = {0xffe69f00, 0xff56b4e9, 0xff009e73, 0xfff0e442, 0xff0072b2, 0xffd55e00, 0xffcc79a7,
                             0xff8dd3c7, 0xffbebada, 0xfffb8072, 0xffb3de69, 0xfffccde5};

/// Whether `at` is inside polygon i, and how far it is from its outline.
std::pair<bool, double> measure(const PolygonSet& set, uint32_t i, Point at) {
    bool in = false;
    double best = std::numeric_limits<double>::infinity();
    for (uint32_t r = set.firstRing[i]; r < set.firstRing[i + 1]; ++r)
        for (uint32_t v = set.rings.ringStart[r]; v + 1 < set.rings.ringStart[r + 1]; ++v) {
            const float* e = &set.rings.xy[size_t(2) * v];
            const Point a{e[0], e[1]}, b{e[2], e[3]};
            best = std::min(best, distanceToSegment(at, a, b));
            if ((a.y > at.y) != (b.y > at.y) && at.x < a.x + (at.y - a.y) / (b.y - a.y) * (b.x - a.x)) in = !in;
        }
    return {in, best};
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

int AnnotationPanel::addStore(std::shared_ptr<const AnnotationStore> store, const QString& name, bool own) {
    for (const auto& [key, s] : sources_)
        if (s.store->path() == store->path()) return -1;
    const QSignalBlocker quiet(this);
    auto* top = new QTreeWidgetItem(this, {tr("%1 (database)").arg(name)});
    const QString path = QString::fromStdString(store->path().string());
    top->setToolTip(0, path + "\n" + (own ? tr("Made in Compass Studio: edits change this file.") : tr("From COMPASS: this file is never changed. Edits go to a copy of the layer, in a file of their own.")));
    top->setText(1, own ? tr("editable") : tr("read-only"));
    top->setForeground(1, palette().placeholderText());
    top->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    const int source = nextKey_++;
    sources_[source] = {store, own ? store : nullptr, name, own, top, {}};
    for (const auto& l : store->layers()) addLayer(source, l, own);
    top->setExpanded(true);
    count(source);
    return source;
}

int AnnotationPanel::addLayer(int source, const AnnotationStore::Layer& layer, bool editable) {
    auto* item = new QTreeWidgetItem(sources_.at(source).item, {QString::fromStdString(layer.name)});
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
    const int key = nextKey_++;
    layers_[key] = {source, editable ? -1 : layer.id, layer.id, QString::fromStdString(layer.name), editable, item, {}};
    for (const auto& g : layer.groups) addGroup(key, g);
    item->setExpanded(true);
    if (layer.groups.empty()) item->setCheckState(0, Qt::Unchecked);
    return key;
}

void AnnotationPanel::addGroup(int layer, const AnnotationStore::Group& group) {
    auto& l = layers_.at(layer);
    const int key = nextKey_++;
    const QColor color(group.color.value_or(kPalette[l.groups.size() % std::size(kPalette)]));
    auto* item = new QTreeWidgetItem(l.item, {QString::fromStdString(group.name)});
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(0, Qt::Unchecked);
    item->setIcon(0, swatch(color));
    item->setData(0, kKey, key);
    item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    item->setForeground(1, palette().placeholderText());
    l.groups.push_back(key);
    GroupEntry g{};
    g.layer = layer, g.id = group.id, g.name = QString::fromStdString(group.name), g.color = color, g.item = item;
    groups_[key] = std::move(g);
}

const std::shared_ptr<const AnnotationStore>& AnnotationPanel::storeOf(const LayerEntry& layer) const {
    const auto& s = sources_.at(layer.source);
    return layer.editable ? s.edits : s.store;
}

void AnnotationPanel::removeGroup(int key) {
    const auto it = groups_.find(key);
    std::erase(layers_.at(it->second.layer).groups, key);
    delete it->second.item;
    groups_.erase(it);
}

void AnnotationPanel::removeLayer(int key) {
    for (const int g : std::vector<int>(layers_.at(key).groups)) removeGroup(g);
    delete layers_.at(key).item;
    layers_.erase(key);
}

void AnnotationPanel::removeStore(int source) {
    {
        const QSignalBlocker quiet(this);
        std::vector<int> mine;
        for (const auto& [key, l] : layers_)
            if (l.source == source) mine.push_back(key);
        for (const int key : mine) removeLayer(key);
        delete sources_.at(source).item;
        sources_.erase(source);
    }
    publish();
}

void AnnotationPanel::setEdits(int source, std::shared_ptr<const AnnotationStore> edits, const std::map<int64_t, int64_t>& copies) {
    {
        const QSignalBlocker quiet(this);
        auto& s = sources_.at(source);
        s.edits = edits;
        if (s.own) s.store = edits;
        std::vector<int> gone;
        for (const auto& [key, l] : layers_)
            if (l.source == source && l.editable && std::none_of(edits->layers().begin(), edits->layers().end(), [&, id = l.id](const auto& e) { return e.id == id; }))
                gone.push_back(key);
        for (const int key : gone) {
            const int64_t original = layers_.at(key).original;
            removeLayer(key);
            for (const auto& l : s.store->layers())  // without its copy the layer shows again
                if (!s.own && l.id == original) addLayer(source, l, false);
        }
        for (const auto& from : edits->layers()) {
            LayerEntry* mine = nullptr;
            int key = -1;
            for (auto& [k, l] : layers_) {
                if (l.source != source) continue;
                const auto copy = copies.find(l.original);
                if ((l.editable && l.id == from.id) || (!l.editable && copy != copies.end() && copy->second == from.id)) mine = &l, key = k;
            }
            if (!mine) {
                addLayer(source, from, true);
                continue;
            }
            const bool became = !mine->editable;
            mine->editable = true, mine->id = from.id, mine->name = QString::fromStdString(from.name);
            mine->item->setText(0, mine->name);
            // a fresh copy has the same objects under other group numbers: what is loaded stays
            const auto matches = [&](int k, const AnnotationStore::Group& g) {
                return became ? groups_.at(k).name == QString::fromStdString(g.name) : groups_.at(k).id == g.id;
            };
            std::vector<int> left;
            for (const int k : mine->groups)
                if (std::none_of(from.groups.begin(), from.groups.end(), [&](const auto& g) { return matches(k, g); })) left.push_back(k);
            for (const int k : left) removeGroup(k);
            for (const auto& g : from.groups) {
                const auto same = std::find_if(mine->groups.begin(), mine->groups.end(), [&](int k) { return matches(k, g); });
                if (same == mine->groups.end()) {
                    addGroup(key, g);
                    continue;
                }
                auto& entry = groups_.at(*same);
                entry.id = g.id, entry.name = QString::fromStdString(g.name);
                entry.item->setText(0, entry.name);
            }
        }
    }
    count(source);
    publish();
}

void AnnotationPanel::count(int source) {
    auto& s = sources_.at(source);
    s.counted = false;
    workers_.start([this, source, store = s.store, edits = s.edits, number = ++s.counting] {
        std::map<int64_t, int64_t> counts[2];
        try {
            if (store != edits)
                for (const auto& [id, n] : store->countObjects()) counts[0][id] = n;
            if (edits)
                for (const auto& [id, n] : edits->countObjects()) counts[1][id] = n;
        } catch (const std::exception& e) {
            qWarning("%s", e.what());
            return;
        }
        QMetaObject::invokeMethod(this, [this, source, number, a = counts[0], b = counts[1]] {
            const auto s = sources_.find(source);
            if (s == sources_.end() || s->second.counting != number) return;
            s->second.counted = true;
            for (auto& [key, g] : groups_) {
                const auto& l = layers_.at(g.layer);
                if (l.source != source) continue;
                const auto& from = l.editable ? b : a;
                const auto n = from.find(g.id);
                g.count = n == from.end() ? 0 : n->second;
                showCount(g);
            }
        });
    });
}

void AnnotationPanel::addToCounts(int source, const std::map<int64_t, int64_t>& byGroup) {
    if (!sources_.at(source).counted) return count(source);  // the count under way may or may not include this
    for (auto& [key, g] : groups_) {
        const auto& l = layers_.at(g.layer);
        const auto n = byGroup.find(g.id);
        if (l.source != source || !l.editable || n == byGroup.end()) continue;
        g.count += n->second;
        showCount(g);
    }
}

void AnnotationPanel::showCount(const GroupEntry& g) {
    const QSignalBlocker quiet(this);
    g.item->setText(1, g.count < 0 ? QString() : QLocale().toString(qlonglong(g.count)));
}

void AnnotationPanel::setUnsaved(int layer, int edits) {
    const QSignalBlocker quiet(this);
    auto& l = layers_.at(layer);
    l.item->setText(0, edits && !sources_.at(l.source).own ? tr("%1 (editable)").arg(l.name) : l.name);
    l.item->setText(1, edits ? tr("%n edit(s)", nullptr, edits) : QString());
    l.item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    l.item->setForeground(1, palette().color(QPalette::Accent));
    l.item->setToolTip(0, edits ? tr("Changed since its last save point. Right-click to save or discard the edits.") : QString());
}

std::optional<AnnotationPanel::Layer> AnnotationPanel::layer(int key) const {
    const auto it = layers_.find(key);
    if (it == layers_.end()) return {};
    const auto& l = it->second;
    Layer out{key, l.source, l.id, l.name, sources_.at(l.source).name, l.editable, l.editable && l.original >= 0, 0, {}};
    for (const int k : l.groups) {
        const auto& g = groups_.at(k);
        out.groups.push_back({k, g.id, g.name, g.color});
        out.objects += std::max<int64_t>(g.count, 0);
    }
    return out;
}

std::vector<AnnotationPanel::Store> AnnotationPanel::stores() const {
    std::vector<Store> out;
    for (const auto& [key, s] : sources_) out.push_back({key, s.name, s.own});
    return out;
}

int AnnotationPanel::storeOf(const QTreeWidgetItem* item) const {
    while (item && item->parent()) item = item->parent();
    for (const auto& [key, s] : sources_)
        if (item && s.item == item) return key;
    return -1;
}

int AnnotationPanel::groupAt(const QPoint& pos) const {
    const auto* item = itemAt(pos);
    const QVariant key = item ? item->data(0, kKey) : QVariant();
    return key.isValid() ? key.toInt() : -1;
}

std::vector<AnnotationPanel::Layer> AnnotationPanel::layers() const {
    std::vector<Layer> out;
    for (const auto& [key, l] : layers_) out.push_back(*layer(key));
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.source < b.source; });
    return out;
}

std::optional<AnnotationPanel::Layer> AnnotationPanel::layerOfGroup(int group) const {
    const auto g = groups_.find(group);
    return g == groups_.end() ? std::nullopt : layer(g->second.layer);
}

std::optional<AnnotationPanel::Layer> AnnotationPanel::layerOf(const QTreeWidgetItem* item) const {
    for (; item; item = item->parent())
        for (const auto& [key, l] : layers_)
            if (l.item == item) return layer(key);
    return {};
}

int AnnotationPanel::groupKey(int source, bool editable, int64_t id) const {
    for (const auto& [key, g] : groups_)
        if (const auto& l = layers_.at(g.layer); g.id == id && l.source == source && l.editable == editable) return key;
    return -1;
}

void AnnotationPanel::clearStores() {
    {
        const QSignalBlocker quiet(this);
        workers_.clear();
        groups_.clear(), layers_.clear(), sources_.clear(), lifted_.clear();
        clear();
    }
    publish();
}

void AnnotationPanel::showAll(bool on) {
    {
        const QSignalBlocker quiet(this);
        for (auto& [key, g] : groups_) g.item->setCheckState(0, on ? Qt::Checked : Qt::Unchecked);
    }
    viewport()->update();
    if (on)
        for (auto& [key, g] : groups_) load(key);
    publish();
}

void AnnotationPanel::show(int group) { groups_.at(group).item->setCheckState(0, Qt::Checked); }
bool AnnotationPanel::isShown(int group) const { return groups_.at(group).item->checkState(0) == Qt::Checked; }

void AnnotationPanel::changed(QTreeWidgetItem* item) {
    const QVariant key = item->data(0, kKey);
    if (!key.isValid()) return;  // a layer: its groups report themselves
    if (item->checkState(0) == Qt::Checked) load(key.toInt());
    publish();
}

void AnnotationPanel::setChanged(int source, const std::map<int64_t, std::optional<ObjectInfo>>& objects) {
    auto& s = sources_.at(source);
    for (const auto& [id, o] : objects) s.changed[id] = o;
    for (auto& [key, g] : groups_)
        if (layers_.at(g.layer).source == source) overlay(g);
    publish();
}

void AnnotationPanel::setLifted(std::set<ObjectRef> objects) {
    if (objects == lifted_) return;
    lifted_ = std::move(objects);
    for (auto& [key, g] : groups_) overlay(g);
    publish();
}

/// Brings `hidden` and `edited` up to date.
void AnnotationPanel::overlay(GroupEntry& g) {
    const auto& l = layers_.at(g.layer);
    if (!g.loaded() || !l.editable) return;
    const auto& s = sources_.at(l.source);
    std::vector<int64_t> ids;
    for (const auto& [id, o] : s.changed) ids.push_back(id);
    for (const auto& r : lifted_)
        if (r.source == l.source && !s.changed.contains(r.id)) ids.push_back(r.id);
    for (auto& part : g.parts) {
        std::unordered_set<int64_t> wanted;
        int64_t least = std::numeric_limits<int64_t>::max(), most = -1;
        for (const int64_t id : ids)
            if (!part.place.contains(id)) wanted.insert(id), part.place[id] = -1, least = std::min(least, id), most = std::max(most, id);
        if (!wanted.empty())
            for (uint32_t i = 0; i < part.set->size(); ++i)
                if (const int64_t id = part.set->ids[i]; id >= least && id <= most && wanted.contains(id)) part.place[id] = i;
        std::vector<uint32_t> hidden;
        for (const int64_t id : ids)
            if (const int64_t at = part.place.at(id); at >= 0) hidden.push_back(uint32_t(at));
        std::sort(hidden.begin(), hidden.end());
        part.hidden = hidden.empty() ? nullptr : std::make_shared<const std::vector<uint32_t>>(std::move(hidden));
    }

    std::array<std::vector<PolygonBatch>, 3> batches;
    for (auto& b : batches) b.resize(1);
    for (const auto& [id, o] : s.changed) {
        if (!o || o->group != g.id || lifted_.contains({l.source, id})) continue;
        const auto type = o->geometry.type;
        const auto kind = type == Geometry::Type::Polygon ? ShapeKind::Polygon : type == Geometry::Type::Line ? ShapeKind::Line : ShapeKind::Point;
        auto& b = batches[size_t(kind)][0];
        if (kind == ShapeKind::Point) {
            const auto& p = o->geometry.parts[0][0];
            if (o->type == 1) b.add(id, float(p.x), float(p.y));  // not a circle
            continue;
        }
        for (const auto& ring : o->geometry.parts) {
            for (const auto& p : ring) b.rings.xy.insert(b.rings.xy.end(), {float(p.x), float(p.y)});
            b.rings.ringStart.push_back(b.rings.vertices());
        }
        const auto box = o->geometry.bounds();
        b.ids.push_back(id), b.boxes.push_back({float(box.x0), float(box.y0), float(box.x1), float(box.y1)});
        b.firstRing.push_back(b.rings.rings());
    }
    for (size_t k = 0; k < g.parts.size(); ++k)
        g.parts[k].edited = batches[k][0].ids.empty() ? nullptr : std::make_shared<const PolygonSet>(std::move(batches[k]), ShapeKind(k));
}

std::optional<ObjectRef> AnnotationPanel::pick(Point at, double radius, bool filled) const {
    std::optional<ObjectRef> around, near[3];  // by ShapeKind
    float smallest = std::numeric_limits<float>::infinity();
    double nearest[3] = {radius, radius, radius};
    for (const auto& [key, g] : groups_) {
        if (!g.loaded() || g.item->checkState(0) != Qt::Checked) continue;
        for (size_t kind = 0; kind < g.parts.size(); ++kind)
            for (const auto& layer : {GroupLayer{g.parts[kind].set, 0, 0, g.parts[kind].hidden}, GroupLayer{g.parts[kind].edited, 0, 0, nullptr}}) {
                if (!layer.polygons) continue;
                const PolygonSet& set = *layer.polygons;
                const auto reached = [&](const cs::Box& b) { return at.x >= b.x0 - radius && at.x <= b.x1 + radius && at.y >= b.y0 - radius && at.y <= b.y1 + radius; };
                for (const auto& c : set.chunks) {
                    if (!reached(c.box)) continue;
                    layer.forRuns(c.first, c.first + c.count, [&](uint32_t from, uint32_t to) {
                        for (uint32_t i = from; i < to; ++i) {
                            if (!reached(set.boxes[i])) continue;
                            const ObjectRef ref{layers_.at(g.layer).source, set.ids[i]};
                            const auto [in, distance] = kind == size_t(ShapeKind::Point) ? std::pair(false, std::hypot(set.rings.xy[2 * i] - at.x, set.rings.xy[2 * i + 1] - at.y))
                                                                                         : measure(set, i, at);
                            // of equal ones the last drawn, which is on top
                            if (kind == size_t(ShapeKind::Polygon) && filled && in && set.areas[i] <= smallest) smallest = set.areas[i], around = ref;
                            if (distance <= nearest[kind]) nearest[kind] = distance, near[kind] = ref;
                        }
                    });
                }
            }
    }
    // points and lines are drawn over polygons
    for (const auto kind : {ShapeKind::Point, ShapeKind::Line})
        if (near[size_t(kind)]) return near[size_t(kind)];
    return around ? around : near[size_t(ShapeKind::Polygon)];
}

void AnnotationPanel::load(int key) {
    GroupEntry& g = groups_.at(key);
    if (g.requested) return;
    g.requested = true;
    workers_.start([this, key, store = storeOf(layers_.at(g.layer)), id = g.id] {
        GroupObjects read;
        QString error;
        try {
            read = store->load(id);
            if (forGpu_) read.polygons->triangles();
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(this, [this, key, read, error] {
            const auto it = groups_.find(key);
            if (it == groups_.end()) return;  // closed meanwhile
            it->second.parts[0].set = read.polygons, it->second.parts[1].set = read.lines, it->second.parts[2].set = read.points;
            if (!read.polygons) {
                it->second.requested = false;
                emit message(error);
            } else {
                overlay(it->second);
                if (forGpu_) prepare(key);  // when the GPU was chosen while it was being read
            }
            publish();
        });
    });
}

void AnnotationPanel::prepare(int key) {
    GroupEntry& g = groups_.at(key);
    const auto& polygons = g.parts[0].set;
    if (!polygons || polygons->hasTriangles() || g.preparing) return;
    g.preparing = true;
    // groups shown come first
    workers_.start([this, key, set = polygons] {
        if (forGpu_) set->triangles();
        QMetaObject::invokeMethod(this, [this, key] {
            const auto it = groups_.find(key);
            if (it == groups_.end()) return;
            it->second.preparing = false;
            if (forGpu_) prepare(key);  // chosen again meanwhile
            publish();
        });
    }, g.item->checkState(0) == Qt::Checked ? 1 : 0);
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
        return (e.second.requested && !e.second.loaded()) || e.second.preparing;
    });
}

void AnnotationPanel::publish() {
    std::vector<GroupLayer> out;
    bool allReady = true;
    for (size_t kind = 0; kind < 3; ++kind)  // points and lines over all polygons
        for (const auto& [key, g] : groups_) {
            const auto& part = g.parts[kind];
            if (!part.set || g.item->checkState(0) != Qt::Checked) continue;
            const bool ready = part.set->hasTriangles();
            allReady &= ready;
            if (part.set->size() && (ready || !drawnByGpu_)) out.push_back({part.set, g.color.rgb(), 0.3f, part.hidden});
            if (part.edited) out.push_back({part.edited, g.color.rgb(), 0.3f, nullptr});  // few, so nothing to prepare
        }
    emit groupsChanged(std::move(out));
    if (!announced_ && allReady) {
        announced_ = true;
        emit preparedForGpu();
    }
    if (busy() != wasBusy_) emit busyChanged(wasBusy_ = !wasBusy_);
}

}  // namespace cs
