#include "ui/annotation_actions.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>

#include "annot/geojson.h"
#include "convert/layer_to_mask.h"
#include "convert/mask_tracer.h"
#include "ui/help_window.h"
#include "ui/icons.h"

namespace cs {
namespace {

std::filesystem::path toPath(const QString& s) { return std::filesystem::path(s.toStdString()); }
QString toText(const std::filesystem::path& p) { return QString::fromStdString(p.string()); }

QStringList namesIn(const QString& text) {
    QStringList out;
    for (const auto& g : text.split(','))
        if (const QString t = g.trimmed(); !t.isEmpty() && !out.contains(t)) out << t;
    return out;
}

QLabel* note(const QString& text) {
    auto* l = new QLabel(text);
    l->setWordWrap(true);
    l->setForegroundRole(QPalette::PlaceholderText);
    return l;
}

/// A Help button, which leaves the dialog open; F1 opens the same page.
void addHelp(QDialog* d, QDialogButtonBox* buttons, const char* topic) {
    HelpWindow::setTopic(d, topic);
    buttons->addButton(QDialogButtonBox::Help);
    QObject::connect(buttons, &QDialogButtonBox::helpRequested, d, [topic] { HelpWindow::open(topic); });
}

/// Name and folder of a file named after the slide.
struct FileForm {
    QLineEdit *name = new QLineEdit, *folder = new QLineEdit;
    QLabel* hint = note({});
    QString slide, suffix;

    FileForm(QDialog* d, QFormLayout* form, const AnnotationActions::Slide& s, const QString& suffix = ".ann.sqlite") : slide(s.name), suffix(suffix) {
        name->setObjectName("name"), folder->setObjectName("folder"), hint->setObjectName("hint");
        folder->setText(toText(s.folder()));
        folder->setMinimumWidth(340);
        auto* browse = new QPushButton(QObject::tr("Browse…"));
        auto* row = new QHBoxLayout;
        row->addWidget(folder), row->addWidget(browse);
        form->addRow(QObject::tr("&Name"), name);
        form->addRow(QObject::tr("&Folder"), row);
        form->addRow(QString(), hint);
        QObject::connect(browse, &QPushButton::clicked, d, [=, this] {
            const QString f = QFileDialog::getExistingDirectory(d, QObject::tr("Folder"), folder->text());
            if (!f.isEmpty()) folder->setText(f);
        });
    }
    /// The file, or nothing while it cannot be made; says why.
    std::optional<std::filesystem::path> file() const {
        std::filesystem::path path;
        const QString why = AnnotationActions::refusal(name->text(), folder->text(), slide, &path, suffix);
        hint->setText(!why.isEmpty() ? why : name->text().trimmed().isEmpty() ? QString() : QObject::tr("File: %1").arg(toText(path.filename())));
        return why.isEmpty() && !name->text().trimmed().isEmpty() ? std::optional(path) : std::nullopt;
    }
};

}  // namespace

AnnotationActions::AnnotationActions(AnnotationPanel* panel, MaskPanel* masks, Editor* editor, std::function<Slide()> slide, Open open, Open openMask, QWidget* window)
    : QObject(window), panel_(panel), masks_(masks), editor_(editor), slide_(std::move(slide)), open_(std::move(open)), openMask_(std::move(openMask)), window_(window) {
    const auto make = [this](const QString& text, const char* key, auto&& f) {
        auto* a = new QAction(text, this);
        if (key[0]) a->setShortcut(QKeySequence(key));
        connect(a, &QAction::triggered, this, f);
        return a;
    };
    new_ = make(tr("&New database…"), "Ctrl+N", [this] { newDatabase(); });
    save_ = make(tr("&Save database"), "Ctrl+S", [this] { editor_->saveStore(current()); });
    revert_ = make(tr("&Revert to saved…"), "", [this] { revert(current()); });
    saveAs_ = make(tr("Save &as new database…"), "Ctrl+Shift+S", [this] { saveAs(current()); });
    close_ = make(tr("&Close database"), "Ctrl+W", [this] { editor_->close(current()); });
    layer_ = make(tr("New &layer…"), "", [this] { newLayer(current()); });
    group_ = make(tr("New &group…"), "", [this] {
        if (const auto l = panel_->layerOfGroup(editor_->target())) newGroup(l->key);
    });
    import_ = make(tr("&Import GeoJSON…"), "", [this] { importGeoJson(current()); });
    export_ = make(tr("&Export as GeoJSON…"), "", [this] { exportGeoJson(current(), -1); });
    exportMask_ = make(tr("Export layer as mas&k…"), "", [this] {
        if (const auto l = currentLayer()) exportMask(l->key);
    });
    convertMask_ = make(tr("Con&vert mask to annotations…"), "", [this] {
        if (const auto m = masks_->current()) convertMask(m->key);
    });
    connect(masks_, &MaskPanel::listChanged, this, &AnnotationActions::refresh);
    connect(masks_, &MaskPanel::convertRequested, this, &AnnotationActions::convertMask);
    move_ = make(tr("Copy or &move selected to…"), "Ctrl+M", [this] { moveSelected(); });
    connect(editor_, &Editor::changed, this, &AnnotationActions::refresh);
    connect(editor_, &Editor::selectionChanged, this, &AnnotationActions::refresh);
    connect(panel_, &QTreeWidget::currentItemChanged, this, &AnnotationActions::refresh);
    refresh();
}

int AnnotationActions::current() const {
    if (const int s = panel_->currentStore(); s >= 0) return s;
    if (const auto l = panel_->layerOfGroup(editor_->target())) return l->source;
    const auto stores = panel_->stores();
    return stores.empty() ? -1 : stores[0].source;
}

std::optional<AnnotationPanel::Layer> AnnotationActions::currentLayer() const {
    if (const auto l = panel_->currentLayer()) return l;
    const int source = current();
    if (const auto l = panel_->layerOfGroup(editor_->target()); l && l->source == source) return l;
    std::optional<AnnotationPanel::Layer> only;
    for (const auto& l : panel_->layers()) {
        if (l.source != source) continue;
        if (only) return {};
        only = l;
    }
    return only;
}

QString AnnotationActions::nameOf(int source) const {
    for (const auto& s : panel_->stores())
        if (s.source == source) return s.name;
    return {};
}

void AnnotationActions::refresh() {
    const int source = current();
    const bool any = source >= 0, edits = any && editor_->unsavedInStore(source) > 0;
    // with several open, say which one
    const QString of = panel_->topLevelItemCount() > 1 ? QString(" “%1”").arg(nameOf(source).replace('&', "&&")) : QString();
    new_->setEnabled(!slide_().name.isEmpty());
    save_->setEnabled(edits), revert_->setEnabled(edits);
    save_->setText(tr("&Save database%1").arg(of)), revert_->setText(tr("&Revert%1 to saved…").arg(of));
    saveAs_->setText(tr("Save%1 &as new database…").arg(of)), close_->setText(tr("&Close database%1").arg(of));
    export_->setText(tr("&Export%1 as GeoJSON…").arg(of));
    for (auto* a : {saveAs_, close_, layer_, import_, export_}) a->setEnabled(any);
    const auto layer = currentLayer();
    exportMask_->setEnabled(layer.has_value());
    exportMask_->setText(tr("Export layer%1 as mas&k…").arg(layer ? QString(" “%1”").arg(QString(layer->name).replace('&', "&&")) : QString()));
    convertMask_->setEnabled(masks_->current().has_value());
    group_->setEnabled(panel_->layerOfGroup(editor_->target()).has_value());
    move_->setEnabled(!editor_->selection().empty());
}

void AnnotationActions::fill(QMenu* menu) const {
    menu->addActions({new_, save_, revert_, saveAs_, close_});
    menu->addSeparator();
    menu->addActions({layer_, group_, move_});
    menu->addSeparator();
    menu->addActions({import_, export_, exportMask_, convertMask_});
}

void AnnotationActions::contextMenu(const QPoint& at) {
    const int source = panel_->storeAt(at), group = panel_->groupAt(at);
    if (source < 0) return;
    QMenu menu(window_);
    if (const auto layer = panel_->layerAt(at)) {
        const int key = layer->key, n = editor_->unsaved(key);
        if (group >= 0) {
            menu.addAction(tr("Draw new objects in this group"), this, [=, this] { editor_->setTarget(group); });
            menu.addAction(tr("Rename group…"), this, [=, this] {
                for (const auto& g : layer->groups)
                    if (g.key == group)
                        if (const auto name = askName(tr("Rename group"), tr("Name"), g.name)) editor_->renameGroup(group, *name);
            });
            menu.addAction(tr("Delete group…"), this, [=, this] { removeGroup(group); })->setEnabled(layer->editable);
            menu.addSeparator();
        }
        menu.addAction(tr("Save edits"), this, [=, this] { editor_->saveLayer(key); })->setEnabled(n > 0);
        menu.addAction(tr("Discard edits…"), this, [=, this] {
            if (confirm(tr("Discard edits"), tr("Revert “%1” to its last save point?").arg(layer->name), tr("%n edit(s), by anyone. Redo brings them back.", nullptr, n), tr("Discard")))
                editor_->discardLayer(key);
        })->setEnabled(n > 0);
        menu.addSeparator();
        menu.addAction(tr("New group…"), this, [=, this] { newGroup(key); });
        menu.addAction(tr("Rename layer…"), this, [=, this] {
            if (const auto name = askName(tr("Rename layer"), tr("Name"), layer->name)) editor_->renameLayer(key, *name);
        });
        menu.addAction(layer->copy ? tr("Delete the editable copy…") : tr("Delete layer…"), this, [=, this] { removeLayer(key); })->setEnabled(layer->editable);
        menu.addAction(tr("Export layer as GeoJSON…"), this, [=, this] { exportGeoJson(source, key); });
        menu.addAction(tr("Export layer as mask…"), this, [=, this] { exportMask(key); });
    } else {
        const bool edits = editor_->unsavedInStore(source) > 0;
        menu.addAction(tr("Save database"), this, [=, this] { editor_->saveStore(source); })->setEnabled(edits);
        menu.addAction(tr("Revert to saved…"), this, [=, this] { revert(source); })->setEnabled(edits);
        menu.addAction(tr("Save as new database…"), this, [=, this] { saveAs(source); });
        menu.addSeparator();
        menu.addAction(tr("New layer…"), this, [=, this] { newLayer(source); });
        menu.addAction(tr("Import GeoJSON…"), this, [=, this] { importGeoJson(source); });
        menu.addAction(tr("Export as GeoJSON…"), this, [=, this] { exportGeoJson(source, -1); });
        menu.addSeparator();
        menu.addAction(tr("Close database"), this, [=, this] { editor_->close(source); });
    }
    menu.exec(panel_->viewport()->mapToGlobal(at));
}

std::optional<QString> AnnotationActions::askName(const QString& title, const QString& label, const QString& now) {
    bool ok = false;
    const QString name = QInputDialog::getText(window_, title, label, QLineEdit::Normal, now, &ok).trimmed();
    return ok && !name.isEmpty() && name != now ? std::optional(name) : std::nullopt;
}

bool AnnotationActions::confirm(const QString& title, const QString& question, const QString& more, const QString& yes) {
    QMessageBox ask(QMessageBox::Question, title, question, QMessageBox::Cancel, window_);
    ask.setInformativeText(more);
    auto* button = ask.addButton(yes, QMessageBox::DestructiveRole);
    ask.exec();
    return ask.clickedButton() == button;
}

// -- databases

QString AnnotationActions::refusal(const QString& name, const QString& folder, const QString& slide, std::filesystem::path* path, const QString& suffix) {
    const QString n = name.trimmed();
    if (n.contains('/') || n.contains('\\') || n.startsWith('.')) return tr("The name cannot contain slashes or begin with a dot.");
    if (!QFileInfo(folder).isDir()) return tr("This folder does not exist.");
    if (!QFileInfo(folder).isWritable()) return tr("Nothing can be written in this folder.");
    *path = toPath(QDir(folder).filePath(slide + "." + n + suffix));
    // never replaced: it could be one of COMPASS
    if (!n.isEmpty() && std::filesystem::exists(*path)) return tr("%1 exists already. Choose another name.").arg(toText(path->filename()));
    return {};
}

void AnnotationActions::newDatabase() {
    const Slide slide = slide_();
    if (slide.name.isEmpty()) return;
    QDialog d(window_);
    d.setObjectName("newDatabase");
    d.setWindowTitle(tr("New database"));
    auto* form = new QFormLayout(&d);
    const FileForm file(&d, form, slide);
    auto *layer = new QLineEdit(tr("annotations")), *groups = new QLineEdit;
    layer->setObjectName("layer"), groups->setObjectName("groups");
    groups->setPlaceholderText(tr("tumour, stroma, necrosis"));
    form->addRow(tr("First &layer"), layer);
    form->addRow(tr("Its &groups"), groups);
    form->addRow(note(tr("Group names separated by commas. More layers and groups can be added later. Every edit is stored in this file at once.")));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* create = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    addHelp(&d, buttons, "annotations.md#making-a-database");
    form->addRow(buttons);
    const auto check = [&, layer, groups, create] { create->setEnabled(file.file().has_value() && !layer->text().trimmed().isEmpty() && !namesIn(groups->text()).isEmpty()); };
    for (auto* e : {file.name, file.folder, layer, groups}) connect(e, &QLineEdit::textChanged, &d, check);
    check();
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    if (d.exec() != QDialog::Accepted) return;
    const auto path = file.file();
    if (!path) return;
    try {
        Sidecar::create(*path, file.name->text().trimmed().toStdString(), slide.info);
    } catch (const std::exception& e) {
        emit message(tr("The database was not created: %1.").arg(QString::fromUtf8(e.what())), true);
        return;
    }
    QSettings().setValue("databaseFolder", file.folder->text());
    if (!open_(*path)) return;
    const int source = panel_->stores().back().source;  // numbers only grow
    editor_->createLayer(source, layer->text().trimmed(), namesIn(groups->text()));
}

void AnnotationActions::saveAs(int source) {
    Slide slide = slide_();
    if (source < 0 || slide.name.isEmpty()) return;
    QDialog d(window_);
    d.setObjectName("saveAs");
    d.setWindowTitle(tr("Save “%1” as new database").arg(nameOf(source)));
    auto* form = new QFormLayout(&d);
    const FileForm file(&d, form, slide);
    form->addRow(note(tr("The new file has all layers with their edits, and is edited directly. The present one stays as it is.")));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* save = buttons->addButton(tr("Save"), QDialogButtonBox::AcceptRole);
    addHelp(&d, buttons, "annotations.md#save-and-revert");
    form->addRow(buttons);
    const auto check = [&, save] { save->setEnabled(file.file().has_value()); };
    for (auto* e : {file.name, file.folder}) connect(e, &QLineEdit::textChanged, &d, check);
    check();
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    if (d.exec() != QDialog::Accepted) return;
    const auto path = file.file();
    if (!path || !editor_->saveAs(source, *path, file.name->text().trimmed())) return;
    QSettings().setValue("databaseFolder", file.folder->text());
    open_(*path);
}

void AnnotationActions::revert(int source) {
    if (confirm(tr("Revert to saved"), tr("Revert “%1” to its last save point?").arg(nameOf(source)),
                tr("%n edit(s), by anyone. Redo brings them back.", nullptr, editor_->unsavedInStore(source)), tr("Revert")))
        editor_->discardStore(source);
}

// -- layers and groups

void AnnotationActions::newLayer(int source) {
    if (source < 0) return;
    QDialog d(window_);
    d.setObjectName("newLayer");
    d.setWindowTitle(tr("New layer in “%1”").arg(nameOf(source)));
    auto* form = new QFormLayout(&d);
    auto *name = new QLineEdit, *groups = new QLineEdit;
    name->setObjectName("name"), groups->setObjectName("groups");
    groups->setPlaceholderText(tr("tumour, stroma, necrosis"));
    groups->setMinimumWidth(300);
    form->addRow(tr("&Name"), name);
    form->addRow(tr("&Groups"), groups);
    form->addRow(note(editor_->isOwn(source) ? tr("Group names separated by commas.")
                                             : tr("Group names separated by commas. The layer is stored in the curation file beside the annotation file, which is not changed.")));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* create = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    addHelp(&d, buttons, "annotations.md#layers-and-groups");
    form->addRow(buttons);
    const auto check = [=] { create->setEnabled(!name->text().trimmed().isEmpty() && !namesIn(groups->text()).isEmpty()); };
    check();
    connect(name, &QLineEdit::textChanged, &d, check);
    connect(groups, &QLineEdit::textChanged, &d, check);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &d, [&] {
        if (editor_->createLayer(source, name->text().trimmed(), namesIn(groups->text()))) d.accept();
    });
    d.exec();
}

void AnnotationActions::newGroup(int layer) {
    const auto l = panel_->layer(layer);
    if (!l) return;
    if (const auto name = askName(tr("New group"), tr("Name of the new group in “%1”").arg(l->name), {})) editor_->createGroup(layer, *name);
}

void AnnotationActions::removeLayer(int key) {
    const auto l = panel_->layer(key);
    if (!l) return;
    const QString more = l->copy ? tr("The edits in it are lost and the layer shows as COMPASS made it.") : tr("%1 object(s) are deleted with it.").arg(QLocale().toString(qlonglong(l->objects)));
    if (confirm(l->copy ? tr("Delete the editable copy") : tr("Delete layer"), tr("Delete “%1”?").arg(l->name),
                more + " " + tr("This cannot be undone. Earlier edits of this database can no longer be undone either."), tr("Delete")))
        editor_->removeLayer(key);
}

void AnnotationActions::removeGroup(int key) {
    const auto l = panel_->layerOfGroup(key);
    if (!l) return;
    for (const auto& g : l->groups)
        if (g.key == key && confirm(tr("Delete group"), tr("Delete the group “%1” of “%2” with its objects?").arg(g.name, l->name),
                                    tr("This cannot be undone. Earlier edits of this database can no longer be undone either, and the layer can only be reverted to its state after this."), tr("Delete")))
            editor_->removeGroup(key);
}

void AnnotationActions::moveSelected() {
    std::vector<ObjectRef> objects;
    for (const auto& s : editor_->selection()) objects.push_back(s.ref);
    if (objects.empty()) return;
    QDialog d(window_);
    d.setObjectName("moveSelected");
    d.setWindowTitle(tr("Copy or move %n object(s)", nullptr, int(objects.size())));
    auto* form = new QFormLayout(&d);
    auto *layer = new QComboBox, *group = new QComboBox;
    layer->setObjectName("toLayer"), group->setObjectName("toGroup");
    layer->setMinimumWidth(300);
    for (const auto& l : panel_->layers())
        if (!l.groups.empty()) layer->addItem(tr("%1 (database) / %2").arg(l.storeName, l.name), l.key);
    const auto list = [=, this] {
        group->clear();
        if (const auto l = panel_->layer(layer->currentData().toInt()))
            for (const auto& g : l->groups) group->addItem(swatch(g.color), g.name, g.key);
    };
    connect(layer, &QComboBox::currentIndexChanged, &d, list);
    if (const auto l = panel_->layerOfGroup(editor_->target())) layer->setCurrentIndex(layer->findData(l->key));
    list();
    form->addRow(tr("To &layer"), layer);
    form->addRow(tr("&Group"), group);
    form->addRow(note(tr("Names and attributes go with the objects.")));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *copy = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole), *move = buttons->addButton(tr("Move"), QDialogButtonBox::ActionRole);
    addHelp(&d, buttons, "editing.md#copy-or-move");
    copy->setObjectName("copy"), move->setObjectName("move");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    int chosen = -1;
    bool moving = false;
    const auto take = [&](bool m) { chosen = group->currentData().toInt(), moving = m, d.accept(); };
    connect(copy, &QPushButton::clicked, &d, [&] { take(false); });
    connect(move, &QPushButton::clicked, &d, [&] { take(true); });
    if (d.exec() == QDialog::Accepted) editor_->transfer(objects, chosen, moving);
}

/// The name, with a number if the database has a layer of that name.
QString AnnotationActions::freeLayerName(int source, const QString& base) const {
    const auto all = panel_->layers();
    QString name = base;
    const auto taken = [&] { return std::any_of(all.begin(), all.end(), [&](const auto& l) { return l.source == source && l.name == name; }); };
    for (int i = 2; taken(); ++i) name = QString("%1 %2").arg(base).arg(i);
    return name;
}

// -- GeoJSON

void AnnotationActions::importGeoJson(int source) {
    if (source < 0) return;
    const QString from = QFileDialog::getOpenFileName(window_, tr("Import GeoJSON into “%1”").arg(nameOf(source)), QSettings().value("geojsonFolder").toString(),
                                                      tr("GeoJSON (*.geojson *.json)"));
    if (from.isEmpty()) return;
    QSettings().setValue("geojsonFolder", QFileInfo(from).absolutePath());
    try {
        GeoJsonImport read;
        if (!editor_->inBackground(tr("Import GeoJSON"), tr("Reading %1…").arg(QFileInfo(from).fileName()), [&](const auto* cancel) { read = readGeoJson(toPath(from), cancel); })) return;
        const QString why = QString::fromStdString(read.why);
        if (read.objects.empty()) return emit message(tr("Nothing was imported: %1.").arg(why.isEmpty() ? tr("the file has no objects") : why), true);
        // a name that is free
        const QString name = freeLayerName(source, QFileInfo(from).completeBaseName());
        if (!editor_->importLayer(source, name, read.groups, read.objects)) return;
        if (read.refused) emit message(tr("Imported %1 objects into “%2”. %3 were left out; the first because %4.").arg(read.objects.size()).arg(name).arg(read.refused).arg(why), true);
        else emit message(tr("Imported %1 objects into “%2”").arg(read.objects.size()).arg(name), false);
    } catch (const std::exception& e) {
        emit message(tr("Not imported: %1.").arg(QString::fromUtf8(e.what())), true);
    }
}

void AnnotationActions::exportGeoJson(int source, int layer) {
    if (source < 0) return;
    std::vector<GeoJsonExport> what;
    QString name = nameOf(source);
    for (const auto& l : panel_->layers()) {
        if (l.source != source || (layer >= 0 && l.key != layer)) continue;
        if (layer >= 0) name += "." + l.name;
        GeoJsonExport e{editor_->storeOf(l.key)->path(), {}, {}};
        for (const auto& g : l.groups) e.groups.push_back(g.id), e.colors[g.id] = g.color.rgb();
        what.push_back(std::move(e));
    }
    QString folder = QSettings().value("geojsonFolder").toString();
    if (!QFileInfo(folder).isDir()) folder = toText(slide_().folder());
    QString to = QFileDialog::getSaveFileName(window_, tr("Export as GeoJSON"), QDir(folder).filePath(slide_().name + "." + name.replace('/', '-') + ".geojson"), tr("GeoJSON (*.geojson)"));
    if (to.isEmpty()) return;
    QSettings().setValue("geojsonFolder", QFileInfo(to).absolutePath());
    try {
        int64_t n = 0;
        if (editor_->inBackground(tr("Export as GeoJSON"), tr("Writing %1…").arg(QFileInfo(to).fileName()), [&](const auto* cancel) { n = writeGeoJson(toPath(to), what, cancel); }))
            emit message(tr("Wrote %1 objects to %2").arg(QLocale().toString(qlonglong(n)), QFileInfo(to).fileName()), false);
    } catch (const std::exception& e) {
        emit message(tr("Not exported: %1.").arg(QString::fromUtf8(e.what())), true);
    }
}

// -- masks

void AnnotationActions::exportMask(int key) {
    const auto layer = panel_->layer(key);
    Slide slide = slide_();
    if (!layer || slide.name.isEmpty()) return;
    if (layer->groups.empty() || layer->groups.size() > 255)
        return emit message(layer->groups.empty() ? tr("“%1” has no groups.").arg(layer->name) : tr("“%1” has %2 groups; a mask has room for 255.").arg(layer->name).arg(layer->groups.size()), true);
    // beside the slide, where it is found again
    if (const auto beside = slide.path.parent_path(); QFileInfo(toText(beside)).isWritable()) slide.folder = [beside] { return beside; };
    QDialog d(window_);
    d.setObjectName("exportMask");
    d.setWindowTitle(tr("Export “%1” as mask").arg(layer->name));
    auto* form = new QFormLayout(&d);
    const FileForm file(&d, form, slide, LabelMap::kSuffix);
    file.name->setText(QString(layer->name).replace('/', '-').replace('\\', '-'));
    form->addRow(note(tr("Every group becomes a label, also hidden ones. Where groups overlap, the later one in the list wins. Points and lines are left out.")));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* save = buttons->addButton(tr("Export"), QDialogButtonBox::AcceptRole);
    addHelp(&d, buttons, "masks.md#export-a-layer-as-a-mask");
    form->addRow(buttons);
    const auto check = [&, save] { save->setEnabled(file.file().has_value()); };
    for (auto* e : {file.name, file.folder}) connect(e, &QLineEdit::textChanged, &d, check);
    check();
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    if (d.exec() != QDialog::Accepted) return;
    const auto path = file.file();
    if (!path) return;

    const auto store = panel_->storeOfLayer(key);
    LayerToMask work;
    work.store = store->path(), work.storeName = store->path().filename().string();
    work.layer = layer->id, work.layerName = layer->name.toStdString(), work.slide = slide.path;
    for (const auto& g : layer->groups) {
        LayerToMask::Group to{g.id, g.name.toStdString(), g.color.rgb()};
        for (const auto& l : store->layers())
            for (const auto& from : l.groups)
                if (from.id == g.id) to.label = from.label;
        work.groups.push_back(std::move(to));
    }
    try {
        LayerToMask::Result result;
        if (!editor_->inBackground(tr("Export as mask"), tr("Writing %1…").arg(toText(path->filename())), [&](const Progress& progress) { result = work.write(*path, progress); })) return;
        openMask_(*path);
        QString text = tr("Wrote %1").arg(toText(path->filename()));
        const QLocale locale;
        if (result.leftOut) text += tr(". Left out, as they have no area: %1 points, lines or circles").arg(locale.toString(qlonglong(result.leftOut)));
        if (result.overlapping) text += tr(". Groups overlap in %1 pixels; the later group has them").arg(locale.toString(qlonglong(result.overlapping)));
        emit message(text, false);
    } catch (const std::exception& e) {
        emit message(tr("Not exported: %1.").arg(QString::fromUtf8(e.what())), true);
    }
}

void AnnotationActions::convertMask(int key) {
    const Slide slide = slide_();
    const auto all = masks_->masks();
    const auto mask = std::find_if(all.begin(), all.end(), [&](const auto& m) { return m.key == key; });
    if (mask == all.end() || slide.name.isEmpty()) return;
    QDialog d(window_);
    d.setObjectName("convertMask");
    d.setWindowTitle(tr("Convert “%1” to annotations").arg(mask->name));
    auto* form = new QFormLayout(&d);
    auto* layer = new QLineEdit;
    auto* into = new QComboBox;
    layer->setObjectName("layer"), into->setObjectName("into");
    into->setMinimumWidth(300);
    for (const auto& s : panel_->stores()) into->addItem(tr("%1 (database)").arg(s.name), s.source);
    into->addItem(tr("New database…"), -1);
    into->setCurrentIndex(std::max(0, into->findData(current())));
    form->addRow(tr("New &layer"), layer);
    form->addRow(tr("&Into"), into);
    const int first = form->rowCount();
    const FileForm file(&d, form, slide);
    file.name->setText(mask->name);
    const int last = form->rowCount();
    auto* where = note({});
    form->addRow(where);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* convert = buttons->addButton(tr("Convert"), QDialogButtonBox::AcceptRole);
    addHelp(&d, buttons, "masks.md#convert-a-mask-to-annotations");
    form->addRow(buttons);
    const auto check = [&, layer, into, convert] {
        const bool fresh = into->currentData().toInt() < 0, ready = file.file().has_value();
        convert->setEnabled(!layer->text().trimmed().isEmpty() && (!fresh || ready));
    };
    const auto choose = [&, layer, into, form, where, first, last] {
        const int source = into->currentData().toInt();
        for (int row = first; row < last; ++row) form->setRowVisible(row, source < 0);
        const QString made = tr("Every label becomes a group, and every connected region a polygon.");
        where->setText(source < 0 || editor_->isOwn(source) ? made : made + " " + tr("The layer is stored in the curation file beside the annotation file, which is not changed."));
        layer->setText(freeLayerName(source, mask->name));
        check();
    };
    choose();
    connect(into, &QComboBox::currentIndexChanged, &d, choose);
    for (auto* e : {layer, file.name, file.folder}) connect(e, &QLineEdit::textChanged, &d, check);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    if (d.exec() != QDialog::Accepted) return;
    try {
        TracedMask traced;
        if (!editor_->inBackground(tr("Convert mask"), tr("Reading “%1”…").arg(mask->name), [&](const Progress& progress) { traced = traceMask(*mask->map->pyramid(), progress); })) return;
        if (!traced.size()) return emit message(tr("“%1” is all background.").arg(mask->name), true);
        // the labels named, and any other that occurs
        std::vector<std::string> groups;
        std::array<size_t, 256> group{};
        QJsonObject labels;
        const auto count = traced.countByLabel();
        for (int value = 1; value < 256; ++value) {
            if (!count[size_t(value)] && !mask->map->labels().contains(value)) continue;
            const Label l = mask->map->label(value);
            group[size_t(value)] = groups.size();
            groups.push_back(l.name);
            labels[QString::number(value)] = QJsonObject{{"name", QString::fromStdString(l.name)}, {"color", QColor::fromRgb(l.color).name()}};
        }
        int source = into->currentData().toInt();
        if (source < 0) {
            const auto path = file.file();
            if (!path) return;
            Sidecar::create(*path, file.name->text().trimmed().toStdString(), slide.info);
            QSettings().setValue("databaseFolder", file.folder->text());
            if (!open_(*path)) return;
            source = panel_->stores().back().source;  // numbers only grow
        }
        const QString name = layer->text().trimmed();
        if (editor_->importLayer(source, name, groups, traced.size(), [&](size_t i) { return Sidecar::NewObject{group[traced.label(i)], traced.geometry(i), {}, {}}; }, labels))
            emit message(tr("Made %1 polygons in “%2”").arg(QLocale().toString(qlonglong(traced.size())), name), false);
    } catch (const std::exception& e) {
        emit message(tr("Not converted: %1.").arg(QString::fromUtf8(e.what())), true);
    }
}

}  // namespace cs
