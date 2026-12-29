#pragma once
#include <QJsonArray>
#include <QObject>
#include <QTimer>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "annot/sidecar.h"
#include "ui/annotation_panel.h"

namespace cs {

/// Selection and editing. Every action is stored at once in the curation database of
/// its store and can be undone; the store is never changed. The first edit of one of
/// its layers asks to make an editable copy. A database made here is edited itself. Changes, also those of other programs
/// with the same file open, reach the panel through the database's log.
class Editor : public QObject {
    Q_OBJECT
public:
    struct Selected {
        ObjectRef ref;
        ObjectInfo info;
        int layer, group;  // keys in the panel
    };

    Editor(AnnotationPanel* panel, QWidget* window);

    /// Adds a store with its curation database, if it has one; false when it is already open.
    bool open(std::shared_ptr<const AnnotationStore> store, const QString& name);
    void close(int source);
    void clear();
    bool isOwn(int source) const;
    /// Grows with every edit shown.
    int64_t revision(int source) const { return sources_.at(source).applied; }
    std::filesystem::path pathOf(int source) const { return sources_.at(source).store->path(); }
    /// Everything of a store and its edits in one new database, made in the background
    /// behind a progress window. False when it failed or was cancelled.
    bool saveAs(int source, const std::filesystem::path& to, const QString& name);

    const std::vector<Selected>& selection() const { return selection_; }
    void select(std::optional<ObjectRef> object, bool toggle = false);
    void selectAll(const std::vector<ObjectRef>& objects);
    void deselect(ObjectRef object);

    /// Group (a key of the panel) that new objects go into; -1: none.
    int target() const { return target_; }
    void setTarget(int group);
    std::vector<QString> attributes() const;

    // Each is one step to undo; false when it was refused or cancelled.
    bool create(const Geometry& geometry);
    bool reshape(const std::vector<std::pair<ObjectRef, Geometry>>& shapes);
    bool removeSelected();
    bool setGroup(const std::vector<ObjectRef>& objects, int group);
    /// Copies or moves objects into a group of any layer of any open database, and selects them there.
    bool transfer(const std::vector<ObjectRef>& objects, int group, bool move);
    bool setValue(const std::vector<ObjectRef>& objects, const QString& name, std::optional<double> value);
    /// Asks to copy the layers of these objects if they cannot be edited yet.
    bool makeEditable(const std::vector<ObjectRef>& objects);

    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    void undo();
    void redo();
    /// Edits made here since the image was opened, and reverting them in one step.
    int sessionEdits() const;
    void discardSession();

    bool createLayer(int source, const QString& name, const QStringList& groups);
    /// A new layer with objects in it, as read from a file.
    bool importLayer(int source, const QString& name, const std::vector<std::string>& groups, const std::vector<Sidecar::NewObject>& objects);
    /// The same with objects made one at a time, and with the labels of the mask they come from.
    bool importLayer(int source, const QString& name, const std::vector<std::string>& groups, size_t count,
                     const std::function<Sidecar::NewObject(size_t)>& object, const QJsonObject& labels);
    bool createGroup(int layer, const QString& name);
    bool renameLayer(int layer, const QString& name);
    bool renameGroup(int group, const QString& name);
    /// Not to be undone, and neither are earlier edits of the same database.
    bool removeLayer(int layer);
    bool removeGroup(int group);
    int unsaved(int layer) const;
    void saveLayer(int layer);
    void discardLayer(int layer);
    /// The same for all layers of a store.
    int unsavedInStore(int source) const;
    void saveStore(int source);
    void discardStore(int source);
    /// The databases to read objects of a layer from.
    std::shared_ptr<const AnnotationStore> storeOf(int layer) const { return panel_->storeOfLayer(layer); }

    /// Looks for changes made by other programs; runs every second.
    void poll();
    /// Runs `work` on another thread, with a progress window if it takes long. False when it
    /// was cancelled; an error is thrown.
    bool inBackground(const QString& title, const QString& text, const std::function<void(const std::atomic<bool>*)>& work);
    /// The same for work that says how far it is.
    bool inBackground(const QString& title, const QString& text, const std::function<void(const Progress&)>& work);

signals:
    void selectionChanged();
    void changed();  // layers, target, what can be undone
    void message(const QString& text, bool error);

private:
    struct Source {
        std::shared_ptr<const AnnotationStore> store;
        std::unique_ptr<Sidecar> sidecar;  // null until there is something to store; of the store itself if own
        bool own = false;
        int64_t applied = 0;               // the last revision shown
        int64_t version = 0;
        std::map<int, int> unsaved;  // by layer key
    };
    struct Step {
        std::vector<std::pair<int, int64_t>> parts;  // source and revision to undo; for redo, the one that undid it
        double time;
        bool here;  // made since the image was opened

        bool in(int source) const { return parts.size() == 1 && parts[0].first == source; }
    };
    std::optional<Selected> look(ObjectRef ref) const;
    void refreshSelection();
    bool ensureEditable(int layer);
    bool copyLayer(Source& s, const AnnotationPanel::Layer& layer);
    Sidecar& sidecarFor(int source);
    bool changeStructure(int source, const std::function<void(Sidecar&)>& change, const QString& failed);
    void forgetHistory(int source);
    void attach(int source, const std::filesystem::path& path);
    void relist(int source);
    void restoreHistory(int source);
    void sync(int source);
    void countUnsaved();
    std::optional<Sidecar::Committed> commit(int source, const QJsonArray& ops, const QString& client);
    std::optional<Sidecar::Committed> act(int source, const QJsonArray& ops);
    void pickTarget();
    bool onLayers(const std::vector<ObjectRef>& objects, const std::function<QJsonObject(ObjectRef)>& make);
    void step(std::vector<Step>& from, std::vector<Step>& to, const char* label, const QString& done);

    AnnotationPanel* panel_;
    QWidget* window_;
    const QString client_;
    std::map<int, Source> sources_;
    std::vector<Selected> selection_;
    int target_ = -1;
    std::vector<Step> undo_, redo_;
    QTimer polling_, counting_;
    bool copying_ = false;
};

}  // namespace cs
