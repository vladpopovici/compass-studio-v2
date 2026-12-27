#include "ui/editor.h"

#include <QEventLoop>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <algorithm>
#include <future>

namespace cs {
namespace {

/// Names this installation in the log, so that its history can be undone after a restart.
QString clientName() {
    QSettings settings;
    QString id = settings.value("client").toString();
    if (id.isEmpty()) settings.setValue("client", id = QString::number(QRandomGenerator::global()->generate64(), 36).left(8));
    return "compass-studio-v2:" + id;
}

QString undoLabel(const QString& client, const std::vector<int64_t>& revisions) {
    QStringList list;
    for (const int64_t r : revisions) list << QString::number(r);
    return client + ":undo:" + list.join(",");
}

QString text(const std::exception& e) { return QString::fromUtf8(e.what()); }

}  // namespace

Editor::Editor(AnnotationPanel* panel, QWidget* window) : QObject(window), panel_(panel), window_(window), client_(clientName()) {
    connect(&polling_, &QTimer::timeout, this, &Editor::poll);
    polling_.start(1000);
    counting_.setSingleShot(true), counting_.setInterval(300);
    connect(&counting_, &QTimer::timeout, this, &Editor::countUnsaved);
}

bool Editor::open(std::shared_ptr<const AnnotationStore> store, const QString& name) {
    const int source = panel_->addStore(store, name);
    if (source < 0) return false;
    sources_[source].store = store;
    if (const auto path = Sidecar::find(store->path()); !path.empty()) {
        try {
            attach(source, path);
        } catch (const std::exception& e) {
            emit message(tr("The edits of %1 cannot be read: %2").arg(name, text(e)), true);
        }
    }
    if (target_ < 0)
        for (const auto& l : panel_->layers())
            if (!l.groups.empty()) {
                target_ = l.groups[0].key;
                break;
            }
    emit changed();
    return true;
}

void Editor::clear() {
    counting_.stop();
    sources_.clear(), undo_.clear(), redo_.clear();
    target_ = -1;
    if (!selection_.empty()) selection_.clear(), emit selectionChanged();
    emit changed();
}

void Editor::attach(int source, const std::filesystem::path& path) {
    auto& s = sources_.at(source);
    s.sidecar = std::make_unique<Sidecar>(path, s.store->path());
    s.version = s.sidecar->dataVersion(), s.applied = s.sidecar->revision();
    relist(source);
    restoreHistory(source);
    counting_.start();
}

void Editor::relist(int source) {
    const auto& s = sources_.at(source);
    panel_->setEdits(source, std::make_shared<const AnnotationStore>(s.sidecar->path()), s.sidecar->forks());
}

void Editor::restoreHistory(int source) {
    static const QRegularExpression label("^:(undo|redo):([\\d,]+)$");
    std::vector<Step> undo, redo;
    const auto takeOut = [](std::vector<Step>& from, int64_t revision) {
        const auto it = std::find_if(from.rbegin(), from.rend(), [&](const Step& x) { return x.revision == revision; });
        if (it == from.rend()) return false;
        from.erase(std::next(it).base());
        return true;
    };
    for (const auto& e : sources_.at(source).sidecar->log(0)) {
        if (!e.client.startsWith(client_)) continue;
        const Step step{source, e.revision, e.time, false};
        const auto m = label.match(e.client.mid(client_.size()));
        if (!m.hasMatch()) {
            undo.push_back(step), redo.clear();
        } else if (m.captured(1) == "undo") {
            bool found = false;
            for (const auto& r : m.captured(2).split(",")) found |= takeOut(undo, r.toLongLong());
            if (found) redo.push_back(step);
        } else {
            takeOut(redo, m.captured(2).toLongLong());
            undo.push_back(step);
        }
    }
    const auto merge = [](std::vector<Step>& to, const std::vector<Step>& more) {
        to.insert(to.end(), more.begin(), more.end());
        std::stable_sort(to.begin(), to.end(), [](const Step& a, const Step& b) { return a.time < b.time; });
    };
    merge(undo_, undo), merge(redo_, redo);
}

// -- selection

std::optional<Editor::Selected> Editor::look(ObjectRef ref) const {
    const auto it = sources_.find(ref.source);
    if (it == sources_.end()) return {};
    try {
        for (const bool editable : {true, false}) {
            const auto& s = it->second;
            const auto o = !editable ? s.store->object(ref.id) : s.sidecar ? s.sidecar->object(ref.id) : std::nullopt;
            if (!o) continue;
            // an object deleted in a copy is still in the store, whose layer is not listed then
            const int group = panel_->groupKey(ref.source, editable, o->group);
            if (group >= 0) return Selected{ref, *o, panel_->layerOfGroup(group)->key, group};
        }
    } catch (const std::exception& e) {
        qWarning("%s", e.what());
    }
    return {};
}

void Editor::select(std::optional<ObjectRef> object, bool toggle) {
    if (!object) {
        if (toggle || selection_.empty()) return;
        selection_.clear();
        emit selectionChanged();
        return;
    }
    const auto it = std::find_if(selection_.begin(), selection_.end(), [&](const Selected& s) { return s.ref == *object; });
    if (toggle && it != selection_.end()) {
        selection_.erase(it);
    } else {
        const auto found = look(*object);
        if (!toggle) selection_.clear();
        if (found) selection_.push_back(*found);
    }
    if (!selection_.empty()) target_ = selection_.back().group;
    emit selectionChanged();
    emit changed();
}

void Editor::deselect(ObjectRef object) {
    std::erase_if(selection_, [&](const Selected& s) { return s.ref == object; });
    emit selectionChanged();
}

void Editor::refreshSelection() {
    if (selection_.empty()) return;
    std::vector<Selected> now;
    for (const auto& s : selection_)
        if (auto found = look(s.ref)) now.push_back(std::move(*found));
    selection_ = std::move(now);
    emit selectionChanged();
}

void Editor::setTarget(int group) {
    target_ = group;
    emit changed();
}

std::vector<QString> Editor::attributes() const {
    std::set<QString> names;
    for (const auto& selected : selection_) {
        const auto& s = sources_.at(selected.ref.source);
        try {
            for (const auto& n : s.store->attributes()) names.insert(QString::fromStdString(n));
            if (s.sidecar)
                for (const auto& n : AnnotationStore(s.sidecar->path()).attributes()) names.insert(QString::fromStdString(n));
        } catch (const std::exception& e) {
            qWarning("%s", e.what());
        }
    }
    return {names.begin(), names.end()};
}

// -- the database

void Editor::sync(int source) {
    auto& s = sources_.at(source);
    const auto entries = s.sidecar->log(s.applied);
    if (entries.empty()) return;
    std::map<int64_t, std::optional<ObjectInfo>> objects;
    std::map<int64_t, int64_t> counts;
    bool layers = false;
    for (const auto& e : entries) {
        s.applied = e.revision;
        const qsizetype n = e.ops.size();
        for (qsizetype i = 0; i < n; ++i) {
            const auto op = e.ops[i].toObject(), inverse = i < e.inverse.size() ? e.inverse[e.inverse.size() - 1 - i].toObject() : QJsonObject();
            const QString kind = op["op"].toString();
            layers |= kind == "fork_layer" || kind == "create_layer";
            if (kind == "create" || kind == "move") ++counts[op["group_id"].toInteger()];
            if (kind == "delete" || kind == "move") --counts[inverse["group_id"].toInteger()];
            if (const auto id = (op.contains("object_id") ? op : inverse)["object_id"]; id.isDouble()) objects[id.toInteger()] = {};
        }
    }
    for (auto& [id, o] : objects) o = s.sidecar->object(id);
    if (layers) relist(source);  // counts too
    else panel_->addToCounts(source, counts);
    if (!objects.empty()) panel_->setChanged(source, objects);
    refreshSelection();
    counting_.start();
    emit changed();
}

void Editor::poll() {
    if (copying_) return;
    for (auto& [key, s] : sources_) {
        if (!s.sidecar) continue;
        try {
            if (const int64_t v = s.sidecar->dataVersion(); v != s.version) s.version = v, sync(key);
        } catch (const std::exception& e) {
            qWarning("%s", e.what());
        }
    }
}

void Editor::countUnsaved() {
    if (copying_) return counting_.start();
    for (const auto& l : panel_->layers()) {
        auto& s = sources_.at(l.source);
        if (!l.editable || !s.sidecar) continue;
        try {
            const int n = int(s.sidecar->unsaved(l.id).size());
            s.unsaved[l.key] = n;
            panel_->setUnsaved(l.key, n);
        } catch (const std::exception& e) {
            qWarning("%s", e.what());
        }
    }
    emit changed();
}

int Editor::unsaved(int layer) const {
    for (const auto& [key, s] : sources_)
        if (const auto it = s.unsaved.find(layer); it != s.unsaved.end()) return it->second;
    return 0;
}

std::optional<Sidecar::Committed> Editor::commit(int source, const QJsonArray& ops, const QString& client) {
    const auto done = sources_.at(source).sidecar->apply(ops, client);
    sync(source);
    return done;
}

std::optional<Sidecar::Committed> Editor::act(int source, const QJsonArray& ops) {
    try {
        const auto done = commit(source, ops, client_);
        undo_.push_back({source, done->revision, double(QDateTime::currentMSecsSinceEpoch()) / 1000, true});
        redo_.clear();
        emit changed();
        return done;
    } catch (const std::exception& e) {
        emit message(tr("Not saved: %1.").arg(text(e)), true);
        return {};
    }
}

// -- copies of the store's layers

bool Editor::ensureEditable(int key) {
    const auto layer = panel_->layer(key);
    if (!layer) return false;
    if (layer->editable) return true;
    auto& s = sources_.at(layer->source);
    try {
        if (!s.sidecar)
            if (const auto path = Sidecar::find(s.store->path()); !path.empty()) {
                attach(layer->source, path);  // made by another program since the store was opened
                if (panel_->layer(key)->editable) return true;
            }
        QMessageBox ask(QMessageBox::Question, tr("Edit a read-only layer"),
                        tr("“%1” comes from the annotation file, which is never changed.").arg(layer->name), QMessageBox::Cancel, window_);
        ask.setObjectName("copyLayer");
        QString more = tr("Edits go to an editable copy in %1, in the same folder. The copy takes the layer's place in the list.")
                           .arg(QString::fromStdString((s.sidecar ? s.sidecar->path() : Sidecar::defaultPath(s.store->path())).filename().string()));
        if (layer->objects > 100000) more += tr("\n\nCopying %1 objects takes about %2 seconds.").arg(QLocale().toString(qlonglong(layer->objects))).arg(1 + layer->objects / 130000);
        ask.setInformativeText(more);
        ask.setDefaultButton(ask.addButton(tr("Make an editable copy"), QMessageBox::AcceptRole));
        ask.exec();
        if (ask.buttonRole(ask.clickedButton()) != QMessageBox::AcceptRole) return false;
        if (!s.sidecar) attach(layer->source, Sidecar::defaultPath(s.store->path()));
        return copyLayer(s, *layer);
    } catch (const std::exception& e) {
        emit message(tr("“%1” could not be copied: %2").arg(layer->name, text(e)), true);
        return false;
    }
}

bool Editor::copyLayer(Source& s, const AnnotationPanel::Layer& layer) {
    std::atomic<bool> cancel = false;
    QEventLoop loop;
    copying_ = true;
    auto work = std::async(std::launch::async, [&] {
        std::exception_ptr error;
        try {
            s.sidecar->fork(layer.id, &cancel);
        } catch (...) {
            error = std::current_exception();
        }
        QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
        return error;
    });
    if (work.wait_for(std::chrono::milliseconds(150)) != std::future_status::ready) {
        QProgressDialog progress(tr("Making an editable copy of “%1”…").arg(layer.name), tr("Cancel"), 0, 0, window_);
        progress.setWindowModality(Qt::ApplicationModal);
        progress.setWindowTitle(tr("Edit a read-only layer"));
        progress.setAutoClose(false), progress.setAutoReset(false);
        connect(&progress, &QProgressDialog::canceled, &progress, [&] {
            cancel = true;
            progress.show();  // until the copying has really stopped
            progress.setLabelText(tr("Cancelling…"));
        });
        progress.show();
        loop.exec();
    }
    const auto error = work.get();
    copying_ = false;
    if (cancel && error) return false;
    if (error) std::rethrow_exception(error);
    sync(layer.source);
    emit message(tr("Editing a copy of “%1”").arg(layer.name), false);
    return true;
}

bool Editor::makeEditable(const std::vector<ObjectRef>& objects) {
    std::set<int> layers;
    for (const auto& r : objects)
        if (const auto s = look(r)) layers.insert(s->layer);
    return !layers.empty() && std::all_of(layers.begin(), layers.end(), [this](int l) { return ensureEditable(l); });
}

bool Editor::createLayer(int source, const QString& name, const QStringList& groups) {
    try {
        auto& s = sources_.at(source);
        if (!s.sidecar) {
            const auto path = Sidecar::find(s.store->path());
            attach(source, path.empty() ? Sidecar::defaultPath(s.store->path()) : path);
        }
        std::vector<std::string> names;
        for (const auto& g : groups) names.push_back(g.toStdString());
        const int64_t made = s.sidecar->createLayer(name.toStdString(), names);
        sync(source);
        for (const auto& l : panel_->layers())
            if (l.source == source && l.editable && l.id == made) {
                target_ = l.groups[0].key;
                panel_->show(target_);
            }
        emit changed();
        emit message(tr("Created “%1”").arg(name), false);
        return true;
    } catch (const std::exception& e) {
        emit message(tr("The layer was not created: %1.").arg(text(e)), true);
        return false;
    }
}

void Editor::saveLayer(int key) {
    const auto layer = panel_->layer(key);
    if (!layer || !layer->editable) return;
    try {
        sources_.at(layer->source).sidecar->save(layer->id);
        sync(layer->source);
        countUnsaved();
        emit message(tr("Saved “%1”").arg(layer->name), false);
    } catch (const std::exception& e) {
        emit message(tr("Not saved: %1.").arg(text(e)), true);
    }
}

void Editor::discardLayer(int key) {
    const auto layer = panel_->layer(key);
    if (!layer || !layer->editable) return;
    try {
        std::vector<int64_t> reverted;
        const auto done = sources_.at(layer->source).sidecar->discard(layer->id, [this](const auto& r) { return undoLabel(client_, r); }, &reverted);
        if (!done) return;
        std::erase_if(undo_, [&](const Step& s) { return s.source == layer->source && std::find(reverted.begin(), reverted.end(), s.revision) != reverted.end(); });
        redo_.push_back({layer->source, done->revision, 0, true});
        sync(layer->source);
        countUnsaved();
        emit message(tr("Discarded the edits of “%1”; Redo brings them back").arg(layer->name), false);
    } catch (const std::exception& e) {
        emit message(tr("The edits were not discarded: %1.").arg(text(e)), true);
    }
}

// -- actions

bool Editor::onLayers(const std::vector<ObjectRef>& objects, const std::function<QJsonObject(ObjectRef)>& make) {
    std::map<int, std::vector<ObjectRef>> byLayer;
    for (const auto& r : objects)
        if (const auto s = look(r)) byLayer[s->layer].push_back(r);
    bool all = !byLayer.empty();
    for (const auto& [layer, refs] : byLayer) {
        if (!ensureEditable(layer)) return false;
        QJsonArray ops;
        for (const auto& r : refs) ops.append(make(r));
        all &= act(refs[0].source, ops).has_value();
    }
    return all;
}

bool Editor::create(const Geometry& geometry) {
    if (const auto why = problem(geometry); !why.empty()) {
        emit message(tr("Not saved: %1.").arg(QString::fromStdString(why)), true);
        return false;
    }
    auto layer = panel_->layerOfGroup(target_);
    if (!layer) {
        emit message(tr("Open an annotation file first: new objects go into one of its layers."), true);
        return false;
    }
    if (!ensureEditable(layer->key)) return false;
    layer = panel_->layerOfGroup(target_);
    const int into = target_;
    const auto group = std::find_if(layer->groups.begin(), layer->groups.end(), [&](const auto& g) { return g.key == into; });
    const auto done = act(layer->source, {QJsonObject{{"op", "create"}, {"group_id", qint64(group->id)}, {"geometry", toJson(geometry)}}});
    if (!done) return false;
    if (!panel_->isShown(into)) panel_->show(into);
    select(ObjectRef{layer->source, done->created.at(0)});
    return true;
}

bool Editor::reshape(const std::vector<std::pair<ObjectRef, Geometry>>& shapes) {
    std::vector<ObjectRef> refs;
    std::map<ObjectRef, QJsonObject> json;
    for (const auto& [ref, g] : shapes) {
        if (const auto why = problem(g); !why.empty()) {
            emit message(tr("Not saved: %1.").arg(QString::fromStdString(why)), true);
            return false;
        }
        refs.push_back(ref), json[ref] = toJson(g);
    }
    return onLayers(refs, [&](ObjectRef r) { return QJsonObject{{"op", "update_geometry"}, {"object_id", qint64(r.id)}, {"geometry", json.at(r)}}; });
}

bool Editor::removeSelected() {
    std::vector<ObjectRef> refs;
    for (const auto& s : selection_) refs.push_back(s.ref);
    return onLayers(refs, [](ObjectRef r) { return QJsonObject{{"op", "delete"}, {"object_id", qint64(r.id)}}; });
}

bool Editor::setGroup(const std::vector<ObjectRef>& objects, int group) {
    const auto layer = panel_->layerOfGroup(group);
    if (!layer || !ensureEditable(layer->key)) return false;
    const auto now = panel_->layerOfGroup(group);
    const auto to = std::find_if(now->groups.begin(), now->groups.end(), [&](const auto& g) { return g.key == group; });
    return onLayers(objects, [&](ObjectRef r) { return QJsonObject{{"op", "move"}, {"object_id", qint64(r.id)}, {"group_id", qint64(to->id)}}; });
}

bool Editor::setValue(const std::vector<ObjectRef>& objects, const QString& name, std::optional<double> value) {
    const QJsonObject values{{name, value ? QJsonValue(*value) : QJsonValue()}};
    return onLayers(objects, [&](ObjectRef r) { return QJsonObject{{"op", "update_attributes"}, {"object_id", qint64(r.id)}, {"values", values}}; });
}

// -- undo and redo: both store the inverse of an earlier step as a new one

void Editor::step(std::vector<Step>& from, std::vector<Step>& to, const char* label, const QString& done) {
    if (from.empty()) return;
    const Step s = from.back();
    from.pop_back();
    try {
        const auto e = sources_.at(s.source).sidecar->entry(s.revision);
        if (!e) throw std::runtime_error("it is not in the log");
        const auto r = commit(s.source, e->inverse, client_ + label + QString::number(s.revision));
        to.push_back({s.source, r->revision, s.time, s.here});
        emit message(done, false);
    } catch (const std::exception& e) {
        emit message(tr("This step cannot be reverted: %1.").arg(text(e)), true);
    }
    emit changed();
}

void Editor::undo() { step(undo_, redo_, ":undo:", tr("Undone")); }
void Editor::redo() { step(redo_, undo_, ":redo:", tr("Redone")); }

int Editor::sessionEdits() const {
    return int(std::count_if(undo_.begin(), undo_.end(), [](const Step& s) { return s.here; }));
}

void Editor::discardSession() {
    std::map<int, std::vector<int64_t>> bySource;  // newest first
    for (auto s = undo_.rbegin(); s != undo_.rend(); ++s)
        if (s->here) bySource[s->source].push_back(s->revision);
    int n = 0;
    for (const auto& [source, revisions] : bySource) {
        try {
            QJsonArray ops;
            for (const int64_t r : revisions) {
                const auto e = sources_.at(source).sidecar->entry(r).value();
                for (const auto& op : e.inverse) ops.append(op);
            }
            const auto done = commit(source, ops, undoLabel(client_, revisions));
            std::erase_if(undo_, [&, key = source](const Step& s) { return s.source == key && s.here; });
            redo_.push_back({source, done->revision, 0, true});
            n += int(revisions.size());
        } catch (const std::exception& e) {
            emit message(tr("The changes were not discarded: %1.").arg(text(e)), true);
        }
    }
    if (n) emit message(tr("Discarded the changes; Redo brings them back"), false);
    emit changed();
}

}  // namespace cs
