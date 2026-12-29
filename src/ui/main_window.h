#pragma once
#include <QLabel>
#include <QMainWindow>
#include <QProgressBar>
#include <QTimer>
#include <filesystem>
#include <string>

#include "ui/annotation_actions.h"
#include "ui/annotation_panel.h"
#include "ui/canvas.h"
#include "ui/display_panel.h"
#include "ui/edit_bar.h"
#include "ui/editor.h"
#include "ui/inspector.h"
#include "ui/map_widgets.h"
#include "ui/mask_panel.h"
#include "ui/object_list.h"
#include "ui/settings.h"
#include "ui/tools.h"

class QDockWidget;

namespace cs {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    /// `device` is the graphics device, empty when there is none.
    MainWindow(const Settings& settings, const std::string& device);

    bool openImage(const std::filesystem::path& path);
    bool openAnnotation(const std::filesystem::path& path);
    /// Adds a mask of the slide to the Masks panel. The masks beside a slide are added with it.
    bool openMask(const std::filesystem::path& path);
    /// Adds the annotation files of the image found in `folder`; returns how many.
    int openAllAnnotations(const std::filesystem::path& folder);
    /// Where they probably are: beside the image, else in "annot" beside its folder,
    /// else the folder chosen last.
    std::filesystem::path annotationFolder() const;
    void apply(const Settings& settings);
    /// True while annotations are read or prepared, or the renderer is being changed.
    bool busy() const { return switching_ || panel_->busy(); }
    ObjectList* list() const { return list_; }

    Canvas* canvas() const { return canvas_; }
    AnnotationPanel* panel() const { return panel_; }
    MaskPanel* masks() const { return masks_; }
    DisplayPanel* display() const { return display_; }
    Editor* editor() const { return editor_; }
    Tools* tools() const { return tools_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildMenus();
    void chooseSettings();
    void about();
    void help();
    void chooseAllAnnotations();
    void showBusy();
    void chooseImage();
    void chooseAnnotation();
    void chooseMask();
    /// Throws when it is no mask of this slide.
    void addMask(const std::filesystem::path& path);
    /// The page of the guide about the panel or tool in use.
    QString helpTopic() const;
    void warn(const QString& text);
    std::filesystem::path databaseFolder() const;
    void say(const QString& text, bool error);

    const std::string device_;
    Settings settings_;
    Canvas* canvas_;
    AnnotationPanel* panel_;
    MaskPanel* masks_;
    DisplayPanel* display_;
    Editor* editor_;
    Tools* tools_;
    EditBar* editBar_;
    Inspector* inspector_;
    AnnotationActions* actions_;
    OverviewMap* map_;
    ObjectList* list_;
    ScaleBar* scaleBar_;
    QDockWidget *dock_, *masksDock_, *displayDock_, *inspectorDock_, *listDock_;
    QLabel* said_;  // over the slide
    QTimer sayFor_;
    QLabel *cursorLabel_, *zoomLabel_, *rendererLabel_, *busyLabel_;
    QProgressBar* busyBar_;
    bool switching_ = false, cursorShown_ = false;
    std::filesystem::path imagePath_;
};

}  // namespace cs
