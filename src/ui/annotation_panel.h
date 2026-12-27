#pragma once
#include <QThreadPool>
#include <QTreeWidget>
#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <set>

#include "annot/annotation_store.h"
#include "render/scene.h"

namespace cs {

/// An object: its number is unique within a store together with its curation database.
struct ObjectRef {
    int source = -1;  // the store, as numbered by the panel
    int64_t id = -1;
    auto operator<=>(const ObjectRef&) const = default;
};

/// The Annotations panel: store, layers, groups. Every group starts unticked; its
/// objects are read in the background when it is first ticked, then kept.
///
/// Editable layers come from the store's curation database. A copy takes the place of
/// the layer it was made from. The polygons read stay as they are: objects changed
/// since are hidden in them and drawn from a small set of their own.
class AnnotationPanel : public QTreeWidget {
    Q_OBJECT
public:
    struct Group {
        int key;
        int64_t id;  // in the store, or in the curation database if the layer is editable
        QString name;
        QColor color;
    };
    struct Layer {
        int key, source;
        int64_t id;
        QString name, storeName;
        bool editable;
        int64_t objects;  // counted so far
        std::vector<Group> groups;
    };

    explicit AnnotationPanel(QWidget* parent = nullptr);
    ~AnnotationPanel() override;

    /// Adds a store and returns its number, or -1 when it is already there.
    int addStore(std::shared_ptr<const AnnotationStore> store, const QString& name);
    void clearStores();
    void showAll(bool on);
    void show(int group);
    bool isShown(int group) const;

    /// The layers of the curation database. `copies`: store layer -> copy.
    void setEdits(int source, std::shared_ptr<const AnnotationStore> edits, const std::map<int64_t, int64_t>& copies);
    /// Current state of objects of the curation database; none: deleted.
    void setChanged(int source, const std::map<int64_t, std::optional<ObjectInfo>>& objects);
    /// Objects not to be drawn, because something else draws them while they are dragged.
    void setLifted(std::set<ObjectRef> objects);
    void addToCounts(int source, const std::map<int64_t, int64_t>& byGroup);
    void setUnsaved(int layer, int edits);

    std::vector<std::pair<int, QString>> stores() const;
    std::vector<Layer> layers() const;
    std::optional<Layer> layer(int key) const;
    std::optional<Layer> layerOfGroup(int group) const;
    std::optional<Layer> layerAt(const QPoint& pos) const;
    /// Key of a group from its number in the store or the curation database; -1 if not listed.
    int groupKey(int source, bool editable, int64_t id) const;

    /// The object shown at a point: the smallest polygon around it (if `filled`), else
    /// the one with the nearest outline within `radius` level-0 px.
    std::optional<ObjectRef> pick(Point at, double radius, bool filled) const;

    /// Prepares the groups for the GPU in the background, those read later too.
    /// preparedForGpu follows once every group shown is ready.
    void prepareForGpu(bool on);
    /// Tells the panel what draws: the GPU is given only groups that are prepared.
    void setDrawnByGpu(bool on);
    /// True while groups are being read or prepared.
    bool busy() const;

signals:
    void groupsChanged(std::vector<cs::GroupLayer> groups);  // to draw, in order
    void message(const QString& text);
    void preparedForGpu();
    void busyChanged(bool busy);

private:
    struct SourceEntry {
        std::shared_ptr<const AnnotationStore> store, edits;
        QString name;
        QTreeWidgetItem* item;
        std::map<int64_t, std::optional<ObjectInfo>> changed;
        int counting = 0;      // counts asked for with an older number are out of date
        bool counted = false;  // the latest have arrived
    };
    struct LayerEntry {
        int source;
        int64_t original;  // in the store; -1 for a layer made here
        int64_t id;
        QString name;
        bool editable;
        QTreeWidgetItem* item;
        std::vector<int> groups;
    };
    struct GroupEntry {
        int layer;
        int64_t id;
        QString name;
        QColor color;
        QTreeWidgetItem* item;
        int64_t count = -1;
        PolygonSetPtr polygons;
        bool requested = false;
        bool preparing = false;
        std::map<int64_t, int64_t> place;  // of changed and lifted objects in `polygons`; -1: not there
        std::shared_ptr<const std::vector<uint32_t>> hidden;
        PolygonSetPtr edited;
    };
    int addLayer(int source, const AnnotationStore::Layer& layer, bool editable);
    void addGroup(int layer, const AnnotationStore::Group& group);
    const std::shared_ptr<const AnnotationStore>& storeOf(const LayerEntry& layer) const;
    void changed(QTreeWidgetItem* item);
    void load(int key);
    void prepare(int key);
    void overlay(GroupEntry& group);
    void count(int source);
    void showCount(const GroupEntry& group);
    void publish();

    std::map<int, SourceEntry> sources_;
    std::map<int, LayerEntry> layers_;
    std::map<int, GroupEntry> groups_;  // by key
    std::set<ObjectRef> lifted_;
    int nextKey_ = 0;
    bool wasBusy_ = false;
    bool drawnByGpu_ = false;
    bool announced_ = true;  // preparedForGpu was sent
    std::atomic<bool> forGpu_ = false;
    QThreadPool workers_;
};

}  // namespace cs
