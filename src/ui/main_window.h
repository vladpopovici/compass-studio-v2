#pragma once
#include <QLabel>
#include <QMainWindow>
#include <filesystem>
#include <string>

#include "ui/annotation_panel.h"
#include "ui/canvas.h"

namespace cs {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    /// `device` is the graphics device, empty when there is none.
    MainWindow(Canvas::Renderer renderer, const std::string& device);

    bool openImage(const std::filesystem::path& path);
    bool openAnnotation(const std::filesystem::path& path);
    int openAllAnnotations();

    Canvas* canvas() const { return canvas_; }
    AnnotationPanel* panel() const { return panel_; }

private:
    void buildMenus(const std::string& device);
    void chooseImage();
    void chooseAnnotation();
    void warn(const QString& text);

    Canvas* canvas_;
    AnnotationPanel* panel_;
    QLabel *cursorLabel_, *zoomLabel_, *rendererLabel_;
    std::filesystem::path imagePath_;
};

}  // namespace cs
