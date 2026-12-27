#pragma once
#include <QLabel>
#include <QMainWindow>
#include <QProgressBar>
#include <filesystem>
#include <string>

#include "ui/annotation_panel.h"
#include "ui/canvas.h"
#include "ui/display_panel.h"
#include "ui/settings.h"

class QDockWidget;

namespace cs {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    /// `device` is the graphics device, empty when there is none.
    MainWindow(const Settings& settings, const std::string& device);

    bool openImage(const std::filesystem::path& path);
    bool openAnnotation(const std::filesystem::path& path);
    /// Adds the annotation files of the image found in `folder`; returns how many.
    int openAllAnnotations(const std::filesystem::path& folder);
    /// Where they probably are: beside the image, else in "annot" beside its folder,
    /// else the folder chosen last.
    std::filesystem::path annotationFolder() const;
    void apply(const Settings& settings);
    /// True while annotations are read or prepared, or the renderer is being changed.
    bool busy() const { return switching_ || panel_->busy(); }

    Canvas* canvas() const { return canvas_; }
    AnnotationPanel* panel() const { return panel_; }
    DisplayPanel* display() const { return display_; }

private:
    void buildMenus();
    void chooseSettings();
    void chooseAllAnnotations();
    void showBusy();
    void chooseImage();
    void chooseAnnotation();
    void warn(const QString& text);

    const std::string device_;
    Settings settings_;
    Canvas* canvas_;
    AnnotationPanel* panel_;
    DisplayPanel* display_;
    QDockWidget *dock_, *displayDock_;
    QLabel *cursorLabel_, *zoomLabel_, *rendererLabel_, *busyLabel_;
    QProgressBar* busyBar_;
    bool switching_ = false, cursorShown_ = false;
    std::filesystem::path imagePath_;
};

}  // namespace cs
