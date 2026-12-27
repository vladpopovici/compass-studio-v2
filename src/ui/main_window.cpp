#include "ui/main_window.h"

#include <QAction>
#include <QActionGroup>
#include <QDockWidget>
#include <QFileDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>
#include <cmath>
#include <exception>

#include "ui/image_dialog.h"

namespace cs {
namespace {

std::filesystem::path toPath(const QString& s) { return std::filesystem::path(s.toStdString()); }
QString toText(const std::filesystem::path& p) { return QString::fromStdString(p.string()); }

}  // namespace

MainWindow::MainWindow(Canvas::Renderer renderer, const std::string& device)
    : canvas_(new Canvas(renderer, this)), panel_(new AnnotationPanel(this)), cursorLabel_(new QLabel), zoomLabel_(new QLabel),
      rendererLabel_(new QLabel) {
    setWindowTitle("Compass Studio");
    resize(1500, 950);
    setCentralWidget(canvas_);

    auto* dock = new QDockWidget(tr("Annotations"), this);
    dock->setObjectName("annotations");
    dock->setWidget(panel_);
    addDockWidget(Qt::LeftDockWidgetArea, dock);
    resizeDocks({dock}, {320}, Qt::Horizontal);

    statusBar()->addWidget(cursorLabel_);
    statusBar()->addPermanentWidget(zoomLabel_);
    statusBar()->addPermanentWidget(rendererLabel_);
    buildMenus(device);

    connect(panel_, &AnnotationPanel::groupsChanged, canvas_, &Canvas::setGroups);
    connect(panel_, &AnnotationPanel::message, this, [this](const QString& text) { statusBar()->showMessage(text, 8000); });
    connect(canvas_, &Canvas::cursorMoved, this, [this](double x, double y) {
        QString text = tr("%1, %2 px").arg(std::floor(x), 0, 'f', 0).arg(std::floor(y), 0, 'f', 0);
        if (const auto* image = canvas_->image(); image && image->micronsPerPixel())
            text += tr("   %1, %2 µm").arg(x * *image->micronsPerPixel(), 0, 'f', 1).arg(y * *image->micronsPerPixel(), 0, 'f', 1);
        cursorLabel_->setText(text);
    });
    connect(canvas_, &Canvas::viewChanged, this, [this] { zoomLabel_->setText(tr("%1 %").arg(canvas_->view().scale * 100, 0, 'g', 3)); });
}

void MainWindow::buildMenus(const std::string& device) {
    auto* file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&Open…"), QKeySequence::Open, this, &MainWindow::chooseImage);
    file->addAction(tr("Open &annotation…"), QKeySequence("Ctrl+Shift+O"), this, &MainWindow::chooseAnnotation);
    file->addAction(tr("&Load all annotations"), QKeySequence("Ctrl+L"), this, [this] {
        if (canvas_->image()) statusBar()->showMessage(tr("%n annotation file(s) added", nullptr, openAllAnnotations()), 5000);
    });
    file->addSeparator();
    file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

    auto* viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->addAction(tr("&Fit"), QKeySequence("0"), canvas_, &Canvas::fit);
    viewMenu->addAction(tr("&Actual pixels"), QKeySequence("1"), this, [this] {
        const View v = canvas_->view();
        canvas_->setView(v.x + v.width / v.scale / 2, v.y + v.height / v.scale / 2, 0);
    });
    const auto centre = [this] { return QPointF(canvas_->width() / 2.0, canvas_->height() / 2.0); };
    viewMenu->addAction(tr("Zoom &in"), QKeySequence("+"), this, [=, this] { canvas_->zoomBy(1, centre()); });
    viewMenu->addAction(tr("Zoom &out"), QKeySequence("-"), this, [=, this] { canvas_->zoomBy(-1, centre()); });
    viewMenu->addSeparator();
    auto* drawing = viewMenu->addMenu(tr("&Drawing"));
    auto* choice = new QActionGroup(this);
    const auto add = [&](const QString& text, Canvas::Renderer r, bool enabled) {
        auto* a = drawing->addAction(text);
        a->setCheckable(true);
        a->setEnabled(enabled);
        a->setChecked(canvas_->renderer() == r);
        choice->addAction(a);
        const auto label = r == Canvas::Renderer::Gpu ? tr("GPU") : tr("CPU");
        if (a->isChecked()) rendererLabel_->setText(label), panel_->setForGpu(r == Canvas::Renderer::Gpu);
        connect(a, &QAction::triggered, this, [this, r, label] {
            canvas_->setRenderer(r);
            panel_->setForGpu(r == Canvas::Renderer::Gpu);
            rendererLabel_->setText(label);
        });
    };
    add(device.empty() ? tr("GPU (none found)") : tr("GPU: %1").arg(QString::fromStdString(device)), Canvas::Renderer::Gpu, !device.empty());
    add(tr("CPU"), Canvas::Renderer::Cpu, true);

    auto* annotations = menuBar()->addMenu(tr("&Annotations"));
    annotations->addAction(tr("&Show all"), this, [this] { panel_->showAll(true); });
    annotations->addAction(tr("&Hide all"), QKeySequence("H"), this, [this] { panel_->showAll(false); });
}

void MainWindow::warn(const QString& text) {
    qWarning("%s", qUtf8Printable(text));
    QMessageBox::warning(this, windowTitle(), text);
}

bool MainWindow::openImage(const std::filesystem::path& path) {
    try {
        auto image = ZarrPyramid::open(path);
        panel_->clearStores();
        canvas_->setImage(std::move(image));
    } catch (const std::exception& e) {
        warn(QString::fromUtf8(e.what()));
        return false;
    }
    imagePath_ = std::filesystem::absolute(path).lexically_normal();
    if (!imagePath_.has_filename()) imagePath_ = imagePath_.parent_path();
    setWindowTitle(tr("%1 – Compass Studio").arg(toText(imagePath_.stem())));
    return true;
}

bool MainWindow::openAnnotation(const std::filesystem::path& path) {
    try {
        auto store = std::make_shared<const AnnotationStore>(path);
        const auto* image = canvas_->image();
        if (image && store->imageWidth() > 0 && (store->imageWidth() != image->width() || store->imageHeight() != image->height()) &&
            QMessageBox::question(this, windowTitle(),
                                  tr("%1 was made for an image of %2 × %3 px; this one has %4 × %5 px. Open it anyway?")
                                      .arg(toText(path.filename())).arg(store->imageWidth()).arg(store->imageHeight())
                                      .arg(image->width()).arg(image->height())) != QMessageBox::Yes)
            return false;
        // "slide.cells.ann.sqlite" is listed as "cells" with "slide.zarr"
        QString name = toText(path.filename());
        if (name.endsWith(".ann.sqlite")) name.chop(int(qstrlen(".ann.sqlite")));
        if (const QString slide = toText(imagePath_.stem()) + "."; name.startsWith(slide)) name.remove(0, slide.size());
        return panel_->addStore(std::move(store), name);
    } catch (const std::exception& e) {
        warn(QString::fromUtf8(e.what()));
        return false;
    }
}

int MainWindow::openAllAnnotations() {
    // beside the image, or in a folder "annot" beside the image's folder
    const auto folder = imagePath_.parent_path();
    int n = 0;
    for (const auto& p : storesOf(imagePath_, {folder, folder.parent_path() / "annot"})) n += openAnnotation(p);
    return n;
}

void MainWindow::chooseImage() {
    QSettings settings;
    ImageDialog dialog(this, settings.value("imageFolder").toString());
    if (dialog.exec() == QDialog::Accepted && openImage(toPath(dialog.chosen())))
        settings.setValue("imageFolder", QFileInfo(dialog.chosen()).absolutePath());
}

void MainWindow::chooseAnnotation() {
    if (!canvas_->image()) return warn(tr("Open an image first."));
    const QString path = QFileDialog::getOpenFileName(this, tr("Open annotation"), toText(imagePath_.parent_path()),
                                                      tr("COMPASS annotations (*.ann.sqlite)"));
    if (!path.isEmpty() && !openAnnotation(toPath(path))) statusBar()->showMessage(tr("Nothing was added"), 5000);
}

}  // namespace cs
