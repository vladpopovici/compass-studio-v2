#include "ui/main_window.h"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QFileDialog>
#include <QKeyEvent>
#include <QMenuBar>
#include <QMenu>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>
#include <cmath>
#include <exception>

#include "ui/about_dialog.h"
#include "ui/help_window.h"
#include "ui/image_dialog.h"
#include "ui/settings_dialog.h"

namespace cs {
namespace {

std::filesystem::path toPath(const QString& s) { return std::filesystem::path(s.toStdString()); }
QString toText(const std::filesystem::path& p) { return QString::fromStdString(p.string()); }

Canvas::Renderer rendererFor(const Settings& settings, const std::string& device) {
    return device.empty() || settings.drawing == Settings::Drawing::Cpu ? Canvas::Renderer::Cpu : Canvas::Renderer::Gpu;
}

}  // namespace

MainWindow::MainWindow(const Settings& settings, const std::string& device)
    : device_(device), settings_(settings), canvas_(new Canvas(rendererFor(settings, device), this)), panel_(new AnnotationPanel(this)), masks_(new MaskPanel(this)),
      display_(new DisplayPanel), editor_(new Editor(panel_, this)), tools_(new Tools(canvas_, panel_, editor_, this)),
      editBar_(new EditBar(panel_, editor_, tools_, this)), inspector_(new Inspector(panel_, editor_)), map_(new OverviewMap(canvas_)), list_(new ObjectList(panel_, editor_, canvas_)), scaleBar_(new ScaleBar(canvas_)), dock_(new QDockWidget(tr("Annotations"), this)), masksDock_(new QDockWidget(tr("Masks"), this)), displayDock_(new QDockWidget(tr("Display"), this)),
      inspectorDock_(new QDockWidget(tr("Properties"), this)), listDock_(new QDockWidget(tr("Objects"), this)), said_(new QLabel(canvas_)),
      cursorLabel_(new QLabel), zoomLabel_(new QLabel), rendererLabel_(new QLabel),
      busyLabel_(new QLabel), busyBar_(new QProgressBar) {
    setWindowTitle("Compass Studio");
    resize(1500, 950);
    setCentralWidget(canvas_);

    actions_ = new AnnotationActions(panel_, masks_, editor_, [this]() -> AnnotationActions::Slide {
        const auto* image = canvas_->image();
        if (!image) return {};
        return {toText(imagePath_.stem()), [this] { return databaseFolder(); }, {image->width(), image->height(), image->micronsPerPixel()}, imagePath_};
    }, [this](const std::filesystem::path& path) { return openAnnotation(path); }, [this](const std::filesystem::path& path) { return openMask(path); }, this);
    dock_->setObjectName("annotations");
    dock_->setWidget(panel_);
    addDockWidget(Qt::LeftDockWidgetArea, dock_);
    masksDock_->setObjectName("masks");
    masksDock_->setWidget(masks_);
    addDockWidget(Qt::LeftDockWidgetArea, masksDock_);
    masksDock_->hide();  // until there are some
    displayDock_->setObjectName("display");
    displayDock_->setWidget(display_);
    addDockWidget(Qt::LeftDockWidgetArea, displayDock_);
    inspectorDock_->setObjectName("properties");
    inspectorDock_->setWidget(inspector_);
    addDockWidget(Qt::RightDockWidgetArea, inspectorDock_);
    listDock_->setObjectName("objectList");
    listDock_->setWidget(list_);
    addDockWidget(Qt::RightDockWidgetArea, listDock_);
    listDock_->hide();
    connect(list_, &ObjectList::message, this, &MainWindow::say);
    resizeDocks({dock_, inspectorDock_}, {320, 290}, Qt::Horizontal);
    addToolBar(editBar_);
    HelpWindow::setTopic(dock_, "annotations.md"), HelpWindow::setTopic(masksDock_, "masks.md"), HelpWindow::setTopic(displayDock_, "viewing.md#display");
    HelpWindow::setTopic(inspectorDock_, "editing.md#properties"), HelpWindow::setTopic(listDock_, "objects.md");
    HelpWindow::setTopic(editBar_, "editing.md");
    qApp->installEventFilter(this);
    connect(editor_, &Editor::message, this, &MainWindow::say);
    connect(tools_, &Tools::hint, this, [this](const QString& text) { say(text, false); });
    connect(display_, &DisplayPanel::changed, this, [this](const SceneStyle& s) { tools_->setFilled(s.fill); });
    panel_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(panel_, &QWidget::customContextMenuRequested, actions_, &AnnotationActions::contextMenu);
    connect(actions_, &AnnotationActions::message, this, &MainWindow::say);
    connect(canvas_, &Canvas::resized, this, [this] { map_->place(), scaleBar_->place(); });
    said_->setObjectName("message");
    said_->setAttribute(Qt::WA_TransparentForMouseEvents);
    said_->setAutoFillBackground(true);
    said_->setMargin(8);
    said_->hide();
    sayFor_.setSingleShot(true);
    connect(&sayFor_, &QTimer::timeout, said_, &QWidget::hide);
    connect(display_, &DisplayPanel::changed, canvas_, &Canvas::setSceneStyle);
    display_->fillAction()->setChecked(QSettings().value("fillPolygons", true).toBool());
    connect(display_->fillAction(), &QAction::toggled, this, [](bool on) { QSettings().setValue("fillPolygons", on); });

    busyBar_->setRange(0, 0);  // no known end
    busyBar_->setTextVisible(false);
    busyBar_->setFixedSize(110, 8);
    statusBar()->addWidget(cursorLabel_);
    statusBar()->addPermanentWidget(busyLabel_);
    statusBar()->addPermanentWidget(busyBar_);
    statusBar()->addPermanentWidget(zoomLabel_);
    statusBar()->addPermanentWidget(rendererLabel_);
    buildMenus();
    showBusy();
    const bool gpu = canvas_->renderer() == Canvas::Renderer::Gpu;
    rendererLabel_->setText(gpu ? tr("GPU") : tr("CPU"));
    panel_->prepareForGpu(gpu);
    panel_->setDrawnByGpu(gpu);

    connect(panel_, &AnnotationPanel::busyChanged, this, &MainWindow::showBusy);
    connect(panel_, &AnnotationPanel::preparedForGpu, this, [this] {
        if (canvas_->renderer() == Canvas::Renderer::Gpu) return;
        panel_->setDrawnByGpu(true);
        canvas_->setRenderer(Canvas::Renderer::Gpu);
        rendererLabel_->setText(tr("GPU"));
    });
    connect(canvas_, &Canvas::drawnCompletely, this, [this](Canvas::Renderer by) {
        if (!switching_ || by != Canvas::Renderer::Gpu) return;
        switching_ = false;
        showBusy();
    });
    connect(masks_, &MaskPanel::shownChanged, canvas_, &Canvas::setMasks);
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

void MainWindow::buildMenus() {
    auto* file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&Open…"), QKeySequence("Ctrl+O"), this, &MainWindow::chooseImage);
    file->addAction(tr("Open &annotation…"), QKeySequence("Ctrl+Shift+O"), this, &MainWindow::chooseAnnotation);
    file->addAction(tr("&Load all annotations…"), QKeySequence("Ctrl+L"), this, &MainWindow::chooseAllAnnotations);
    file->addAction(tr("Open &mask…"), this, &MainWindow::chooseMask);
    file->addSeparator();
    file->addAction(tr("&Settings…"), QKeySequence("Ctrl+,"), this, &MainWindow::chooseSettings);
    file->addSeparator();
    file->addAction(tr("&Quit"), QKeySequence("Ctrl+Q"), this, &QWidget::close);

    editBar_->fill(menuBar()->addMenu(tr("&Edit")));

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
    auto* panel = dock_->toggleViewAction();
    panel->setText(tr("Annotations &panel"));
    panel->setShortcut(QKeySequence("["));
    viewMenu->addAction(display_->fillAction());
    viewMenu->addSeparator();
    const auto toggle = [&](const QString& text, const char* key, const char* setting, QWidget* what) {
        auto* a = viewMenu->addAction(text);
        a->setCheckable(true);
        a->setShortcut(QKeySequence(key));
        a->setChecked(QSettings().value(setting, true).toBool());
        what->setVisible(a->isChecked());
        connect(a, &QAction::toggled, what, [=](bool on) { what->setVisible(on), QSettings().setValue(setting, on); });
    };
    toggle(tr("Overview &map"), "N", "overviewMap", map_);
    toggle(tr("&Scale bar"), "", "scaleBar", scaleBar_);
    viewMenu->addSeparator();
    viewMenu->addAction(panel);
    masksDock_->toggleViewAction()->setText(tr("&Masks panel"));
    viewMenu->addAction(masksDock_->toggleViewAction());
    displayDock_->toggleViewAction()->setText(tr("&Display panel"));
    viewMenu->addAction(displayDock_->toggleViewAction());
    inspectorDock_->toggleViewAction()->setText(tr("P&roperties panel"));
    inspectorDock_->toggleViewAction()->setShortcut(QKeySequence("]"));
    viewMenu->addAction(inspectorDock_->toggleViewAction());
    listDock_->toggleViewAction()->setText(tr("O&bjects list"));
    listDock_->toggleViewAction()->setShortcut(QKeySequence("B"));
    viewMenu->addAction(listDock_->toggleViewAction());
    editBar_->toggleViewAction()->setText(tr("&Editing tools"));
    viewMenu->addAction(editBar_->toggleViewAction());

    auto* annotations = menuBar()->addMenu(tr("&Annotations"));
    actions_->fill(annotations);
    annotations->addSeparator();
    annotations->addAction(tr("&Next object of the list"), QKeySequence("F3"), this, [this] { list_->step(1); });
    annotations->addAction(tr("&Previous object of the list"), QKeySequence("Shift+F3"), this, [this] { list_->step(-1); });
    annotations->addSeparator();
    annotations->addAction(tr("Show all"), this, [this] { panel_->showAll(true); });
    annotations->addAction(tr("&Hide all"), QKeySequence("H"), this, [this] { panel_->showAll(false); });

    // Qt has no right-aligned menus: a second bar in the corner looks and works the same
    auto* right = new QMenuBar(menuBar());
    auto* help = right->addMenu(tr("&Help"));
    help->addAction(tr("&User guide"), this, [] { HelpWindow::open("index.md"); });
    help->addAction(tr("&Help on what is in use"), QKeySequence("F1"), this, &MainWindow::help);
    help->addAction(tr("&Commands and keys"), this, [] { HelpWindow::open("reference.md"); });
    help->addAction(tr("&What’s new"), this, [] { HelpWindow::open("whats-new.md"); });
    right->addAction(tr("A&bout"), this, &MainWindow::about);
    menuBar()->setCornerWidget(right, Qt::TopRightCorner);
}

QString MainWindow::helpTopic() const {
    if (const QString t = HelpWindow::topicOf(QApplication::focusWidget()); !t.isEmpty()) return t;
    switch (tools_->tool()) {
        case Tools::Tool::Select: return "index.md";
        case Tools::Tool::Measure: return "viewing.md#measuring";
        case Tools::Tool::Shape: return "editing.md#changing-shapes";
        default: return "editing.md#drawing";
    }
}

void MainWindow::help() { HelpWindow::open(helpTopic()); }

/// F1 in a dialog: it blocks the shortcuts of this window.
bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_F1)
        if (auto* dialog = QApplication::activeModalWidget(); dialog && watched->isWidgetType() && dialog->isAncestorOf(static_cast<QWidget*>(watched))) {
            HelpWindow::open(HelpWindow::topicOf(static_cast<QWidget*>(watched)));
            return true;
        }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::about() {
    const bool gpu = canvas_->renderer() == Canvas::Renderer::Gpu;
    AboutDialog(gpu ? tr("GPU: %1").arg(QString::fromStdString(device_)) : tr("CPU"), this).exec();
}

/// Offered for new databases: where those of this image are, if anything can be written there.
std::filesystem::path MainWindow::databaseFolder() const {
    const auto folder = annotationFolder();
    if (QFileInfo(toText(folder)).isWritable()) return folder;
    const QString last = QSettings().value("databaseFolder").toString();
    return toPath(QFileInfo(last).isDir() ? last : QDir::homePath());
}

void MainWindow::say(const QString& text, bool error) {
    if (error) qWarning("%s", qUtf8Printable(text));
    QPalette p = palette();
    p.setColor(QPalette::Window, error ? QColor("#6e1f24") : p.color(QPalette::ToolTipBase));
    p.setColor(QPalette::WindowText, error ? QColor(Qt::white) : p.color(QPalette::ToolTipText));
    said_->setPalette(p);
    said_->setText(text);
    said_->adjustSize();
    said_->move((canvas_->width() - said_->width()) / 2, canvas_->height() - said_->height() - 16);
    said_->raise();
    said_->show();
    sayFor_.start(error ? 6000 : 3000);
}

void MainWindow::warn(const QString& text) {
    qWarning("%s", qUtf8Printable(text));
    QMessageBox::warning(this, windowTitle(), text);
}

bool MainWindow::openImage(const std::filesystem::path& path) {
    try {
        auto image = ZarrPyramid::open(path);
        tools_->clear();
        editor_->clear();
        panel_->clearStores();
        masks_->clearMasks();
        inspector_->setMicronsPerPixel(image->micronsPerPixel());
        canvas_->setImage(image);
        map_->setImage(std::move(image));
        scaleBar_->update();
    } catch (const std::exception& e) {
        warn(QString::fromUtf8(e.what()));
        return false;
    }
    imagePath_ = std::filesystem::absolute(path).lexically_normal();
    if (!imagePath_.has_filename()) imagePath_ = imagePath_.parent_path();
    QStringList refused;
    for (const auto& mask : LabelMap::of(imagePath_, imagePath_.parent_path())) {
        try {
            addMask(mask);
        } catch (const std::exception& e) {
            refused << QString::fromUtf8(e.what());
        }
    }
    masksDock_->setVisible(!masks_->masks().empty());
    if (!refused.isEmpty()) say(refused.join("\n"), true);
    actions_->refresh();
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
        return editor_->open(std::move(store), name);
    } catch (const std::exception& e) {
        warn(QString::fromUtf8(e.what()));
        return false;
    }
}

void MainWindow::addMask(const std::filesystem::path& path) {
    const auto map = LabelMap::open(std::filesystem::absolute(path).lexically_normal());
    const auto *image = canvas_->image(), *mask = map->pyramid().get();
    if (mask->width() != image->width() || mask->height() != image->height())
        throw std::runtime_error(tr("%1 is a mask of an image of %2 × %3 px; this one has %4 × %5 px")
                                     .arg(toText(path.filename())).arg(mask->width()).arg(mask->height()).arg(image->width()).arg(image->height()).toStdString());
    // "slide.regions.map.zarr" is listed as "regions" with "slide.zarr"
    QString name = toText(path.filename());
    if (name.endsWith(LabelMap::kSuffix)) name.chop(int(qstrlen(LabelMap::kSuffix)));
    if (const QString slide = toText(imagePath_.stem()) + "."; name.startsWith(slide)) name.remove(0, slide.size());
    masks_->add(map, name);
}

bool MainWindow::openMask(const std::filesystem::path& path) {
    try {
        addMask(path);
    } catch (const std::exception& e) {
        warn(QString::fromUtf8(e.what()));
        return false;
    }
    masksDock_->show();
    return true;
}

int MainWindow::openAllAnnotations(const std::filesystem::path& folder) {
    int n = 0;
    for (const auto& p : storesOf(imagePath_, {folder})) n += openAnnotation(p);
    return n;
}

std::filesystem::path MainWindow::annotationFolder() const {
    const auto beside = imagePath_.parent_path();
    for (const auto& folder : {beside, beside.parent_path() / "annot"})
        if (!storesOf(imagePath_, {folder}).empty()) return folder;
    const QString last = QSettings().value("annotationFolder").toString();
    return QFileInfo(last).isDir() ? toPath(last) : beside;
}

void MainWindow::apply(const Settings& settings) {
    settings_ = settings;
    const auto wanted = rendererFor(settings, device_);
    if (wanted == Canvas::Renderer::Cpu) {
        // at once; anything still being prepared for the GPU is dropped
        switching_ = false;
        panel_->prepareForGpu(false);
        panel_->setDrawnByGpu(false);
        if (canvas_->renderer() != wanted) canvas_->setRenderer(wanted);
        rendererLabel_->setText(tr("CPU"));
    } else if (canvas_->renderer() != wanted && !switching_) {
        // the CPU goes on drawing until the annotations are ready for the GPU
        switching_ = true;
        showBusy();
        panel_->prepareForGpu(true);
    }
    showBusy();
}

void MainWindow::showBusy() {
    const bool on = busy();
    busyLabel_->setText(switching_ ? tr("Switching to the GPU…") : tr("Loading annotations…"));
    busyLabel_->setVisible(on);
    busyBar_->setVisible(on);
    if (on == cursorShown_) return;
    cursorShown_ = on;
    if (on) QApplication::setOverrideCursor(Qt::BusyCursor);
    else QApplication::restoreOverrideCursor();
}

void MainWindow::chooseSettings() {
    SettingsDialog dialog(settings_, QString::fromStdString(device_), this);
    if (dialog.exec() != QDialog::Accepted || dialog.settings() == settings_) return;
    dialog.settings().save();
    apply(dialog.settings());
}

void MainWindow::chooseAllAnnotations() {
    if (!canvas_->image()) return warn(tr("Open an image first."));
    QFileDialog dialog(this, tr("Load all annotations from folder"), toText(annotationFolder()));
    dialog.setOption(QFileDialog::DontUseNativeDialog);  // shows the files too, as a check
    dialog.setFileMode(QFileDialog::Directory);
    dialog.setOption(QFileDialog::ShowDirsOnly, false);
    dialog.setLabelText(QFileDialog::Accept, tr("Load"));
    if (dialog.exec() != QDialog::Accepted) return;
    const QString chosen = dialog.selectedFiles().value(0);
    const auto folder = toPath(chosen);
    if (storesOf(imagePath_, {folder}).empty())
        return warn(tr("There are no annotations of this image in %1. Their names are %2.ann.sqlite or %2.*.ann.sqlite.")
                        .arg(QFileInfo(chosen).fileName(), toText(imagePath_.stem())));
    QSettings().setValue("annotationFolder", chosen);
    statusBar()->showMessage(tr("Annotation files added: %1").arg(openAllAnnotations(folder)), 5000);
}

void MainWindow::chooseImage() {
    QSettings settings;
    ImageDialog dialog(this, settings.value("imageFolder").toString());
    if (dialog.exec() == QDialog::Accepted && openImage(toPath(dialog.chosen())))
        settings.setValue("imageFolder", QFileInfo(dialog.chosen()).absolutePath());
}

void MainWindow::chooseMask() {
    if (!canvas_->image()) return warn(tr("Open an image first."));
    ImageDialog dialog(this, toText(imagePath_.parent_path()), tr("Open mask"), tr("Mask:"));
    if (dialog.exec() == QDialog::Accepted) openMask(toPath(dialog.chosen()));
}

void MainWindow::chooseAnnotation() {
    if (!canvas_->image()) return warn(tr("Open an image first."));
    const QString path = QFileDialog::getOpenFileName(this, tr("Open annotation"), toText(imagePath_.parent_path()),
                                                      tr("COMPASS annotations (*.ann.sqlite)"));
    if (!path.isEmpty() && !openAnnotation(toPath(path))) statusBar()->showMessage(tr("Nothing was added"), 5000);
}

}  // namespace cs
