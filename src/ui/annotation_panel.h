#pragma once
#include <QThreadPool>
#include <QTreeWidget>
#include <atomic>
#include <map>
#include <memory>

#include "annot/annotation_store.h"
#include "render/scene.h"

namespace cs {

/// The Annotations panel: store, layers, groups. Every group starts unticked; its
/// objects are read in the background when it is first ticked, then kept.
class AnnotationPanel : public QTreeWidget {
    Q_OBJECT
public:
    explicit AnnotationPanel(QWidget* parent = nullptr);
    ~AnnotationPanel() override;

    /// Adds a store; false when it is already there.
    bool addStore(std::shared_ptr<const AnnotationStore> store, const QString& name);
    void clearStores();
    void showAll(bool on);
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
    struct Group {
        std::shared_ptr<const AnnotationStore> store;
        int64_t id;
        QColor color;
        PolygonSetPtr polygons;
        bool requested = false;
        bool preparing = false;
    };
    void changed(QTreeWidgetItem* item);
    void load(int key);
    void prepare(int key);
    void publish();

    std::map<int, Group> groups_;  // by key, in panel order
    std::map<int, QTreeWidgetItem*> items_;
    int nextKey_ = 0;
    bool wasBusy_ = false;
    bool drawnByGpu_ = false;
    bool announced_ = true;  // preparedForGpu was sent
    std::atomic<bool> forGpu_ = false;
    QThreadPool workers_;
};

}  // namespace cs
