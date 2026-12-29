#pragma once
#include <QObject>
#include <filesystem>
#include <functional>
#include <optional>

#include "annot/sidecar.h"
#include "ui/editor.h"
#include "ui/mask_panel.h"

class QAction;
class QMenu;

namespace cs {

/// The commands on whole databases, layers and groups, with their questions: for the
/// Annotations menu and for a right click in the panel.
class AnnotationActions : public QObject {
    Q_OBJECT
public:
    /// What the window knows about the image.
    struct Slide {
        QString name;  // empty: no image is open
        std::function<std::filesystem::path()> folder;  // offered for new databases
        Sidecar::ImageInfo info;
        std::filesystem::path path = {};
    };
    using Open = std::function<bool(const std::filesystem::path&)>;
    AnnotationActions(AnnotationPanel* panel, MaskPanel* masks, Editor* editor, std::function<Slide()> slide, Open open, Open openMask, QWidget* window);

    void fill(QMenu* menu) const;
    void refresh();
    void contextMenu(const QPoint& at);

    /// Why a database cannot get this name there, or empty. `path` receives its file.
    static QString refusal(const QString& name, const QString& folder, const QString& slide, std::filesystem::path* path, const QString& suffix = ".ann.sqlite");

    void newDatabase();
    void saveAs(int source);
    void newLayer(int source);
    void moveSelected();
    void importGeoJson(int source);
    void exportGeoJson(int source, int layer);  // layer -1: all
    void exportMask(int layer);
    void convertMask(int mask);

signals:
    void message(const QString& text, bool error);

private:
    /// The database the menu acts on: of the row chosen in the panel, else of the group for
    /// new objects; -1: none.
    int current() const;
    /// The layer it acts on, chosen in the same way.
    std::optional<AnnotationPanel::Layer> currentLayer() const;
    QString freeLayerName(int source, const QString& name) const;
    std::optional<QString> askName(const QString& title, const QString& label, const QString& now);
    bool confirm(const QString& title, const QString& question, const QString& more, const QString& yes);
    QString nameOf(int source) const;
    void revert(int source);
    void removeLayer(int layer);
    void removeGroup(int group);
    void newGroup(int layer);

    AnnotationPanel* panel_;
    MaskPanel* masks_;
    Editor* editor_;
    std::function<Slide()> slide_;
    Open open_, openMask_;
    QWidget* window_;
    QAction *new_, *save_, *revert_, *saveAs_, *close_, *layer_, *group_, *import_, *export_, *move_, *exportMask_, *convertMask_;
};

}  // namespace cs
