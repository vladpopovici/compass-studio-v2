// Tests of the windows; run with QT_QPA_PLATFORM=offscreen.
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>

#include <sqlite3.h>

#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDockWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QSettings>
#include <QSignalSpy>
#include <QSlider>
#include <QStyleOption>
#include <QTimer>

#include "annot/sidecar.h"
#include "ui/about_dialog.h"
#include "ui/image_dialog.h"
#include "ui/main_window.h"
#include "ui/settings_dialog.h"
#include "ui/theme.h"

namespace {

/// An image without any tile (all background), and annotation files with one empty group each.
QString makeSlide(const QString& folder) {
    const QString image = folder + "/slides/s.zarr";
    QDir().mkpath(image + "/0");
    const auto write = [](const QString& path, const char* text) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write(text);
    };
    write(image + "/zarr.json", R"({"zarr_format":3,"node_type":"group","attributes":{"level_count":1,"base_mpp":0.5}})");
    write(image + "/0/zarr.json", R"({"zarr_format":3,"node_type":"array","shape":[900,700,3],"data_type":"uint8","fill_value":255,
        "chunk_grid":{"name":"regular","configuration":{"chunk_shape":[4096,4096,3]}},
        "chunk_key_encoding":{"name":"default","configuration":{"separator":"/"}},
        "codecs":[{"name":"sharding_indexed","configuration":{"chunk_shape":[512,512,3],"codecs":[{"name":"bytes"},{"name":"blosc"}],
        "index_codecs":[{"name":"bytes"},{"name":"crc32c"}],"index_location":"end"}}]})");
    return image;
}

void makeStore(const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    sqlite3* db = nullptr;
    sqlite3_open(path.toUtf8().constData(), &db);
    sqlite3_exec(db,
                 "CREATE TABLE meta(key, value); INSERT INTO meta VALUES('schema_version','1');"
                 "CREATE TABLE layers(layer_id INTEGER PRIMARY KEY, name); INSERT INTO layers VALUES(1,'l');"
                 "CREATE TABLE groups(group_id INTEGER PRIMARY KEY, layer_id, name); INSERT INTO groups VALUES(1,1,'g');"
                 "CREATE TABLE objects(object_id INTEGER PRIMARY KEY, type_code, min_x, min_y, max_x, max_y, wkb);"
                 "CREATE TABLE object_groups(object_id, group_id);",
                 nullptr, nullptr, nullptr);
    sqlite3_close(db);
}

/// Two squares of 100 px, one in the other's neighbour group, and a small one inside the first.
void makeCells(const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    const std::filesystem::path made = (path + ".made").toStdString();
    { cs::Sidecar s(made, "none"); }  // has the schema of a store
    sqlite3* db = nullptr;
    sqlite3_open(made.c_str(), &db);
    const auto square = [](int id, double x, double y, double side) {
        const cs::Geometry g{cs::Geometry::Type::Polygon, {{{x, y}, {x + side, y}, {x + side, y + side}, {x, y + side}, {x, y}}}};
        const auto wkb = cs::toWkb(g);
        return QString("INSERT INTO objects VALUES(%1, 4, 'cell %1', x'%2', NULL, %3, %4, %5, %6);").arg(id)
            .arg(QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(wkb.data()), qsizetype(wkb.size())).toHex())).arg(x).arg(y).arg(x + side).arg(y + side);
    };
    const QString sql = "PRAGMA journal_mode = DELETE; INSERT INTO layers VALUES(1,'cells'); INSERT INTO groups VALUES(1,1,'a'),(2,1,'b');" +
        square(5, 100, 100, 100) + square(6, 120, 120, 20) + square(7, 400, 400, 100) +
        "INSERT INTO object_groups VALUES(5,1),(6,1),(7,2); INSERT INTO scalar_attributes VALUES(1,'size');"
        "INSERT INTO object_scalar_sparse VALUES(5, x'01000000', x'00002040'); DELETE FROM meta WHERE key LIKE 'cs%'";
    char* error = nullptr;
    if (sqlite3_exec(db, sql.toUtf8().constData(), nullptr, nullptr, &error)) qFatal("%s", error);
    sqlite3_close(db);
    std::filesystem::rename(made, path.toStdString());
}

/// A window with the cells shown at one screen px per image px, and the mouse in image px.
struct Editing {
    QTemporaryDir dir;
    QString store = dir.filePath("annot/s.cells.ann.sqlite");
    cs::MainWindow w{{}, ""};
    Editing() {
        makeCells(store);
        w.show();
        if (!w.openImage(makeSlide(dir.path()).toStdString()) || !w.openAnnotation(store.toStdString())) qFatal("no slide");
        w.panel()->showAll(true);
        while (w.busy()) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        w.canvas()->setView(300, 300, 0);
        w.activateWindow();
        if (!QTest::qWaitForWindowActive(&w)) qFatal("no shortcuts");
    }
    QPoint at(double x, double y) {
        const auto v = w.canvas()->view();
        return QPoint(int(std::lround(x - v.x)), int(std::lround(y - v.y)));
    }
    void click(double x, double y, Qt::KeyboardModifiers m = {}) { QTest::mouseClick(w.canvas(), Qt::LeftButton, m, at(x, y)); }
    void drag(double x0, double y0, double x1, double y1) {
        const QPoint from = at(x0, y0), to = at(x1, y1);  // before the slide moves
        QTest::mousePress(w.canvas(), Qt::LeftButton, {}, from);
        for (const double t : {0.3, 0.7, 1.0}) {
            const QPoint p = from + t * (to - from);
            QMouseEvent move(QEvent::MouseMove, p, w.canvas()->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, {});
            QApplication::sendEvent(w.canvas(), &move);
        }
        QTest::mouseRelease(w.canvas(), Qt::LeftButton, {}, to);
    }
    void key(Qt::Key k, Qt::KeyboardModifiers m = {}) {
        w.activateWindow();  // a question asked before may have been the active one
        if (!QTest::qWaitForWindowActive(&w)) qFatal("no shortcuts");
        QTest::keyClick(&w, k, m);
    }
    /// Answers the next question about copying a layer.
    void answer(bool yes) {
        QTimer::singleShot(10, &w, [this, yes] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) return answer(yes);  // not asked yet
            ++asked;
            for (auto* b : box->buttons())
                if (box->buttonRole(b) == (yes ? QMessageBox::AcceptRole : QMessageBox::RejectRole)) return b->click();
        });
    }
    const std::vector<cs::Editor::Selected>& selected() { return w.editor()->selection(); }
    std::vector<int64_t> ids() {
        std::vector<int64_t> out;
        for (const auto& s : selected()) out.push_back(s.ref.id);
        return out;
    }
    int asked = 0;
};

double luminance(QColor c) {
    const auto f = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * f(c.redF()) + 0.7152 * f(c.greenF()) + 0.0722 * f(c.blueF());
}
double contrast(QColor a, QColor b) {
    const double x = luminance(a) + 0.05, y = luminance(b) + 0.05;
    return std::max(x, y) / std::min(x, y);
}

QAction* action(QWidget& window, const QString& text) {
    for (auto* a : window.findChildren<QAction*>())
        if (a->text().remove('&') == text) return a;
    return nullptr;
}

}  // namespace

class UiTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QVERIFY(settingsFolder_.isValid());
        cs::applyTheme(*qApp);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsFolder_.path());
        QCoreApplication::setOrganizationName("test");
        QCoreApplication::setApplicationName("test");
    }

    void checkBoxesShowInEveryState() {
        const QPalette palette = QApplication::palette();
        for (const auto element : {QStyle::PE_IndicatorItemViewItemCheck, QStyle::PE_IndicatorCheckBox})
            for (const auto value : {QStyle::State_Off, QStyle::State_On, QStyle::State_NoChange})
                for (const auto more : {QStyle::State_None, QStyle::State_Selected, QStyle::State_MouseOver}) {
                    const bool row = element == QStyle::PE_IndicatorItemViewItemCheck, selected = more == QStyle::State_Selected;
                    if (selected && !row) continue;
                    const QColor back = palette.color(selected ? QPalette::Highlight : row ? QPalette::Base : QPalette::Window);
                    QImage image(24, 24, QImage::Format_RGB32);
                    image.fill(back);
                    QPainter painter(&image);
                    QStyleOption option;
                    option.rect = {4, 4, 16, 16};
                    option.palette = palette;
                    option.state = QStyle::State_Enabled | value | more;
                    QApplication::style()->drawPrimitive(element, &option, &painter);
                    // the middle of each side
                    for (const auto& [from, step] : {std::pair{QPoint(2, 12), QPoint(1, 0)}, {QPoint(21, 12), QPoint(-1, 0)},
                                                     {QPoint(12, 2), QPoint(0, 1)}, {QPoint(12, 21), QPoint(0, -1)}}) {
                        double best = 0;
                        for (int i = 0; i < 5; ++i) best = std::max(best, contrast(image.pixelColor(from + i * step), back));
                        QVERIFY2(best >= 3, qPrintable(QString::number(best)));  // the least WCAG asks for controls
                    }
                }
    }

    void displayPanelChangesThePicture() {
        QTemporaryDir dir;
        cs::MainWindow w({}, "");
        w.show();
        QVERIFY(w.openImage(makeSlide(dir.path()).toStdString()));
        auto* fill = action(w, "Fill polygons");
        QVERIFY(fill && fill->isChecked() && action(w, "Display panel"));
        QSignalSpy changed(w.display(), &cs::DisplayPanel::changed);
        w.findChild<QSlider*>("imageOpacity")->setValue(40);
        w.findChild<QSlider*>("annotationOpacity")->setValue(70);
        w.display()->findChild<QCheckBox*>()->click();
        QCOMPARE(changed.size(), 3);
        const auto style = changed.last()[0].value<cs::SceneStyle>();
        QVERIFY(style.imageOpacity == 0.4f && style.annotationOpacity == 0.7f && !style.fill && !fill->isChecked());
        // the choice of filling is remembered, the sliders start at 100 %
        cs::MainWindow next({}, "");
        QVERIFY(!next.display()->sceneStyle().fill && next.display()->sceneStyle().imageOpacity == 1);
        fill->trigger();
        QVERIFY(w.display()->sceneStyle().fill);
    }

    void closedPanelComesBackFromTheViewMenu() {
        cs::MainWindow w({}, "");
        w.show();
        auto* dock = w.findChild<QDockWidget*>("annotations");
        auto* item = action(w, "Annotations panel");
        QVERIFY(dock && item && dock->isVisible() && item->isChecked());
        dock->close();
        QVERIFY(!dock->isVisible() && !item->isChecked());
        item->trigger();
        QVERIFY(dock->isVisible() && item->isChecked());
    }

    void aboutStandsAtTheRightAndShowsTheVersion() {
        QApplication::setApplicationVersion("1.2.3");
        cs::MainWindow w({}, "");
        w.show();
        auto* bar = qobject_cast<QMenuBar*>(w.menuBar()->cornerWidget());
        QVERIFY(bar && bar->isVisible() && bar->geometry().right() > w.width() - 10);
        QVERIFY(bar->x() > w.menuBar()->actionGeometry(w.menuBar()->actions().last()).right());
        QString copied;
        QTimer::singleShot(0, [&] {
            auto* d = qobject_cast<cs::AboutDialog*>(QApplication::activeModalWidget());
            QVERIFY(d);
            for (auto* b : d->findChildren<QPushButton*>())
                if (b->text() == "&Copy") b->click();
            copied = QApplication::clipboard()->text();
            d->reject();
        });
        QTest::mouseClick(bar, Qt::LeftButton, {}, bar->actionGeometry(bar->actions().last()).center());
        QVERIFY(copied.contains("Version: 1.2.3") && copied.contains("Drawing: CPU"));
    }

    void drawingIsChosenInSettingsAndRemembered() {
        using Drawing = cs::Settings::Drawing;
        QVERIFY(cs::Settings::load().drawing == Drawing::Automatic);
        cs::MainWindow w({}, "Some card");
        QVERIFY(!action(w, "Drawing"));  // no longer under View
        QTimer::singleShot(0, [&] {
            auto* d = qobject_cast<cs::SettingsDialog*>(QApplication::activeModalWidget());
            QVERIFY(d);
            d->findChild<QComboBox*>("drawing")->setCurrentIndex(2);
            d->accept();
        });
        action(w, "Settings…")->trigger();
        QVERIFY(cs::Settings::load().drawing == Drawing::Cpu);
        QVERIFY(w.canvas()->renderer() == cs::Canvas::Renderer::Cpu);
        QVERIFY(!w.busy());
        // without a graphics card the CPU draws whatever was chosen
        cs::MainWindow none({Drawing::Gpu}, "");
        QVERIFY(none.canvas()->renderer() == cs::Canvas::Renderer::Cpu);
    }

    void allAnnotationsComeFromTheChosenFolder() {
        QTemporaryDir dir;
        const QString image = makeSlide(dir.path()), other = dir.filePath("elsewhere");
        makeStore(other + "/s.one.ann.sqlite");
        makeStore(other + "/s.two.ann.sqlite");
        makeStore(other + "/t.one.ann.sqlite");  // of another slide
        cs::MainWindow w({}, "");
        w.show();
        QVERIFY(w.openImage(image.toStdString()));
        QCOMPARE(w.annotationFolder(), std::filesystem::path(dir.filePath("slides").toStdString()));
        QTimer::singleShot(0, [&] {
            auto* d = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            QVERIFY(d);
            d->setDirectory(other);
            d->selectFile(other);
            QMetaObject::invokeMethod(d, "accept");
        });
        action(w, "Load all annotations…")->trigger();
        QCOMPARE(w.panel()->topLevelItemCount(), 2);
        QCOMPARE(w.panel()->topLevelItem(0)->text(0), "one (database)");
        QCOMPARE(w.annotationFolder(), std::filesystem::path(other.toStdString()));  // offered next time
        makeStore(dir.filePath("annot/s.ann.sqlite"));
        QCOMPARE(w.annotationFolder(), std::filesystem::path(dir.filePath("annot").toStdString()));

        // ticking a group makes it busy until it is read
        w.panel()->showAll(true);
        QVERIFY(w.busy() && QApplication::overrideCursor());
        QTRY_VERIFY(!w.busy());
        QVERIFY(!QApplication::overrideCursor());
        // closing the image while groups are read does not leave it busy
        w.panel()->clearStores();
        QCOMPARE(w.openAllAnnotations(other.toStdString()), 2);
        w.panel()->showAll(true);
        QVERIFY(w.openImage(image.toStdString()));
        QVERIFY(!w.busy() && !QApplication::overrideCursor());
    }

    void folderWithoutAnnotationsIsReported() {
        QTemporaryDir dir;
        cs::MainWindow w({}, "");
        QVERIFY(w.openImage(makeSlide(dir.path()).toStdString()));
        bool told = false;
        QTimer::singleShot(0, [&] {
            QTimer::singleShot(0, [&] {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                told = box && box->text().contains("no annotations");
                if (box) box->accept();
            });
            auto* d = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            QVERIFY(d);
            d->selectFile(dir.filePath("slides"));
            QMetaObject::invokeMethod(d, "accept");
        });
        action(w, "Load all annotations…")->trigger();
        QVERIFY(told);
        QCOMPARE(w.panel()->topLevelItemCount(), 0);
    }

    void clickingSelectsAndShowsTheProperties() {
        Editing e;
        e.click(180, 180);
        QCOMPARE(e.ids(), std::vector<int64_t>{5});
        e.click(130, 130);
        QCOMPARE(e.ids(), std::vector<int64_t>{6});  // the smaller of two around the point
        e.click(180, 180, Qt::ShiftModifier);
        QCOMPARE(e.ids(), (std::vector<int64_t>{6, 5}));
        e.click(130, 130, Qt::ShiftModifier);
        QCOMPARE(e.ids(), std::vector<int64_t>{5});
        auto* panel = e.w.findChild<cs::Inspector*>();
        const auto text = [&](const char* name) { auto* l = panel->findChild<QLabel*>(name); return l && panel->widget()->isAncestorOf(l) ? l->text() : QString(); };
        QTRY_COMPARE(text("title"), "cell 5");
        QCOMPARE(text("area"), QLocale().toString(2500.0, 'f', 0) + " µm²");  // 0.5 µm per px
        QCOMPARE(panel->findChild<QLineEdit*>("value:size")->text(), "2.5");
        // moving the slide is not a click, a click beside everything clears
        const auto before = e.w.canvas()->view();
        e.drag(300, 300, 320, 310);
        QCOMPARE(e.ids().size(), 1);
        QCOMPARE(e.w.canvas()->view().x, before.x - 20);
        e.click(300, 300);
        QVERIFY(e.ids().empty());
        // outlines only: the inside is not part of the drawing
        action(e.w, "Fill polygons")->setChecked(false);
        e.click(180, 180);
        QVERIFY(e.ids().empty());
        e.click(200, 180);
        QCOMPARE(e.ids(), std::vector<int64_t>{5});
        e.key(Qt::Key_Escape);
        QVERIFY(e.ids().empty());
        // looking does not make a curation file
        QVERIFY(cs::Sidecar::find(e.store.toStdString()).empty());
        action(e.w, "Fill polygons")->setChecked(true);
    }

    void shapesAreChangedInACopy() {
        Editing e;
        const auto stamp = QFileInfo(e.store).lastModified();
        e.click(450, 450);
        e.key(Qt::Key_E);
        e.answer(false);
        e.drag(450, 450, 470, 450);
        QTRY_COMPARE(e.asked, 1);
        QVERIFY(cs::Sidecar::find(e.store.toStdString()).empty() && !e.w.editor()->canUndo());
        e.answer(true);
        e.drag(450, 450, 470, 450);
        QTRY_COMPARE(e.asked, 2);
        QTRY_VERIFY(!cs::Sidecar::find(e.store.toStdString()).empty());
        QCOMPARE(e.ids(), std::vector<int64_t>{7});  // still selected
        const auto box = [&] { return e.selected().at(0).info.geometry.bounds(); };
        e.drag(450, 450, 470, 440);  // inside: moves
        QVERIFY(box().x0 == 420 && box().y0 == 390 && box().x1 == 520);
        e.w.canvas()->drawNow();
        const auto picture = e.w.canvas()->grabFrame();
        QCOMPARE(picture.pixelColor(e.at(405, 470)), QColor(Qt::white));  // gone from its old place
        QVERIFY(picture.pixelColor(e.at(510, 470)) != QColor(Qt::white));
        e.drag(420, 390, 410, 380);  // a vertex, the one that closes the ring
        QVERIFY(box().x0 == 410 && box().y0 == 380 && e.selected()[0].info.geometry.vertices() == 5);
        e.drag(520, 440, 560, 440);  // an edge: a new vertex
        QVERIFY(box().x1 == 560 && e.selected()[0].info.geometry.vertices() == 6);
        e.click(560, 440, Qt::AltModifier);
        QVERIFY(box().x1 == 520 && e.selected()[0].info.geometry.vertices() == 5);
        // an outline crossing itself is refused and goes back
        const auto was = e.selected()[0].info.geometry;
        e.drag(410, 380, 600, 440);
        QVERIFY(e.selected()[0].info.geometry == was);
        // the changed object is what the mouse finds
        e.key(Qt::Key_V);
        e.click(300, 300);
        e.click(415, 395);
        QCOMPARE(e.ids(), std::vector<int64_t>{7});
        for (int i = 0; i < 4; ++i) e.key(Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(!e.w.editor()->canUndo() && box().x0 == 400 && box().x1 == 500);
        e.key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(box().x0 == 420 && e.w.editor()->canRedo());
        QCOMPARE(e.asked, 2);
        QCOMPARE(QFileInfo(e.store).lastModified(), stamp);

        // after a restart: the copy in place of the layer, and the history
        cs::MainWindow next({}, "");
        QVERIFY(next.openImage(e.dir.filePath("slides/s.zarr").toStdString()) && next.openAnnotation(e.store.toStdString()));
        QCOMPARE(next.panel()->layers().size(), 1);
        QVERIFY(next.panel()->layers()[0].editable && next.editor()->canUndo() && next.editor()->canRedo() && next.editor()->sessionEdits() == 0);
        next.editor()->undo();
        // the first window hears of it
        e.w.editor()->poll();
        QVERIFY(box().x0 == 400);
    }

    void newShapesGoIntoTheChosenGroup() {
        Editing e;
        e.answer(true);
        const auto b = e.w.panel()->layers()[0].groups[1];
        e.w.editor()->setTarget(b.key);
        e.key(Qt::Key_R);
        e.drag(300, 100, 340, 160);
        QCOMPARE(e.asked, 1);
        QCOMPARE(e.selected().size(), 1);
        QVERIFY(e.selected()[0].group == b.key && e.selected()[0].info.geometry.area() == 2400);
        QVERIFY(e.ids()[0] >= cs::Sidecar::kNewIds);
        e.key(Qt::Key_P);
        e.click(300, 200), e.click(350, 200), e.click(350, 250), e.click(420, 280);
        e.key(Qt::Key_Backspace);  // the last vertex, not the selected object
        e.key(Qt::Key_Return);
        QVERIFY(e.selected()[0].info.geometry.area() == 1250 && !e.w.tools()->isDrawing());
        e.click(300, 300), e.click(350, 300);
        QTest::mouseClick(e.w.canvas(), Qt::LeftButton, {}, e.at(350, 350));
        QTest::mouseDClick(e.w.canvas(), Qt::LeftButton, {}, e.at(350, 350));
        QVERIFY(e.selected()[0].info.geometry.area() == 1250 && !e.w.tools()->isDrawing());
        e.key(Qt::Key_C);
        e.drag(200, 300, 280, 340);
        QVERIFY(std::abs(e.selected()[0].info.geometry.area() - 3.1416 * 40 * 20) < 10);
        e.key(Qt::Key_D);
        e.drag(200, 400, 260, 400);  // a line has no area
        QCOMPARE(e.w.editor()->sessionEdits(), 4);
        const auto count = [&] { return e.w.panel()->layers()[0].objects; };
        QTRY_COMPARE(count(), 7);
        e.key(Qt::Key_V);
        e.key(Qt::Key_Delete);
        QVERIFY(e.selected().empty());
        QTRY_COMPARE(count(), 6);
        // everything back, then again
        e.w.editor()->discardSession();
        QTRY_COMPARE(count(), 3);
        QVERIFY(!e.w.editor()->canUndo());
        e.w.editor()->redo();
        QTRY_COMPARE(count(), 6);
        // save point of the layer
        const int layer = e.w.panel()->layers()[0].key;
        QTRY_VERIFY(e.w.editor()->unsaved(layer) > 0);
        e.w.editor()->saveLayer(layer);
        QCOMPARE(e.w.editor()->unsaved(layer), 0);
        e.click(180, 180);
        e.key(Qt::Key_Delete);
        QTRY_COMPARE(e.w.editor()->unsaved(layer), 1);
        e.w.editor()->discardLayer(layer);
        QTRY_COMPARE(count(), 6);
        QVERIFY(e.w.editor()->createLayer(e.w.panel()->stores()[0].source, "mine", {"x", "y"}));
        QCOMPARE(e.w.panel()->layers().size(), 2);
        QVERIFY(!e.w.editor()->createLayer(e.w.panel()->stores()[0].source, "mine", {"x"}));
    }

    void propertiesAreEdited() {
        Editing e;
        auto* panel = e.w.findChild<cs::Inspector*>();
        e.click(180, 180);
        e.answer(true);
        const auto field = [&](const QString& name) -> QLineEdit* {
            for (auto* f : panel->widget()->findChildren<QLineEdit*>(name)) return f;
            return nullptr;
        };
        const auto info = [&]() -> const cs::ObjectInfo& { return e.selected().at(0).info; };
        QTRY_VERIFY(field("value:size"));
        field("value:size")->setText("4");
        QTest::keyClick(field("value:size"), Qt::Key_Return);
        QVERIFY(info().values.at("size") == 4 && e.asked == 1);
        QTest::qWait(1);  // the panel is made anew
        QCOMPARE(field("value:size")->text(), "4");
        field("value:size")->setText("abc");
        QTest::keyClick(field("value:size"), Qt::Key_Return);
        QVERIFY(info().values.at("size") == 4 && field("value:size")->text() == "4");
        field("newName")->setText("grade"), field("newValue")->setText("3");
        QTest::keyClick(field("newValue"), Qt::Key_Return);
        QCOMPARE(info().values.at("grade"), 3);
        QTRY_VERIFY(field("value:grade"));
        // the group
        auto* box = panel->widget()->findChild<QComboBox*>("group");
        box->setCurrentIndex(1);
        emit box->activated(1);
        QCOMPARE(e.selected()[0].group, e.w.panel()->layers()[0].groups[1].key);
        // several at once, one step to undo
        e.click(450, 450, Qt::ShiftModifier);
        QTRY_VERIFY(panel->widget()->findChild<QWidget*>("all"));
        field("newName")->setText("grade"), field("newValue")->setText("1.5");
        QTest::keyClick(field("newValue"), Qt::Key_Return);
        QVERIFY(e.selected()[0].info.values.at("grade") == 1.5 && e.selected()[1].info.values.at("grade") == 1.5);
        e.w.editor()->undo();
        QVERIFY(e.selected()[0].info.values.at("grade") == 3 && !e.selected()[1].info.values.contains("grade"));
        // letters typed into a field are not tools
        QTest::qWait(1);
        e.w.activateWindow();
        field("newName")->setFocus();
        QTest::keyClicks(field("newName"), "perv");
        QCOMPARE(field("newName")->text(), "perv");
        QTest::keyClick(field("newName"), Qt::Key_Backspace);
        QVERIFY(e.w.tools()->tool() == cs::Tools::Tool::Select && e.selected().size() == 2);
    }

    /// Fills in and closes the dialog called `name` once it is open.
    static void onDialog(const QString& name, std::function<void(QDialog*)> f) {
        QTimer::singleShot(10, qApp, [=] {
            auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!d || (!name.isEmpty() && d->objectName() != name)) return onDialog(name, f);
            f(d);
        });
    }
    static QPushButton* button(QWidget* d, const QString& text) {
        for (auto* b : d->findChildren<QPushButton*>())
            if (b->text().remove('&') == text) return b;
        qFatal("no button %s", qPrintable(text));
    }

    void ownDatabasesAreEditedDirectly() {
        Editing e;
        auto *panel = e.w.panel();
        auto* editor = e.w.editor();
        const QString folder = QFileInfo(e.store).path();
        QStringList hints;
        onDialog("newDatabase", [&](QDialog* d) {
            QCOMPARE(d->findChild<QLineEdit*>("folder")->text(), folder);  // beside the others of this image
            auto* create = button(d, "Create");
            d->findChild<QLineEdit*>("groups")->setText("tumour, stroma,, tumour");
            for (const char* name : {"", "a/b", "cells", "mine"}) {
                d->findChild<QLineEdit*>("name")->setText(name);
                hints << d->findChild<QLabel*>("hint")->text() + (create->isEnabled() ? "+" : "");
            }
            create->click();
        });
        action(e.w, "New database…")->trigger();
        QCOMPARE(hints.size(), 4);
        QVERIFY(hints[0].isEmpty() && !hints[1].endsWith('+') && !hints[2].endsWith('+') && hints[3] == "File: s.mine.ann.sqlite+");
        const QString path = folder + "/s.mine.ann.sqlite";
        QVERIFY(QFile::exists(path));
        QCOMPARE(panel->topLevelItemCount(), 2);
        auto* top = panel->topLevelItem(1);
        QVERIFY(top->text(0) == "mine (database)" && top->text(1) == "editable" && panel->topLevelItem(0)->text(1) == "read-only");
        const auto layer = [&] { return panel->layers().at(1); };
        QVERIFY(layer().editable && !layer().copy && layer().groups.size() == 2 && layer().groups[1].name == "stroma");
        QCOMPARE(editor->target(), layer().groups[0].key);

        // drawn and changed without any question, in the file itself
        e.key(Qt::Key_X);
        e.click(300, 200);
        QCOMPARE(e.selected().size(), 1);
        QVERIFY(e.selected()[0].info.geometry.type == cs::Geometry::Type::Point && e.asked == 0);
        e.key(Qt::Key_L);
        e.click(300, 300), e.click(350, 300);
        e.click(350, 350);
        e.key(Qt::Key_Return);
        QVERIFY(e.selected()[0].info.geometry.type == cs::Geometry::Type::Line && e.selected()[0].info.geometry.length() == 100);
        QTRY_VERIFY(!e.w.busy());
        e.key(Qt::Key_E);
        // the point and the line are picked and moved; a vertex of the line too
        e.click(302, 201);
        QVERIFY(e.selected().at(0).info.geometry.type == cs::Geometry::Type::Point);
        e.drag(300, 200, 310, 220);
        const auto moved = e.selected()[0].info.geometry.parts[0][0];
        QVERIFY(std::abs(moved.x - 310) <= 1 && std::abs(moved.y - 220) <= 1);
        e.click(325, 300);
        QVERIFY(e.selected().at(0).info.geometry.type == cs::Geometry::Type::Line);
        e.drag(350, 350, 350, 400);
        QVERIFY(std::abs(e.selected()[0].info.geometry.length() - 150) <= 1 && e.selected()[0].info.geometry.parts[0].size() == 3);
        QCOMPARE(e.asked, 0);
        QVERIFY(cs::Sidecar::find(path.toStdString()).empty());
        QVERIFY(cs::Sidecar(path.toStdString()).object(1)->geometry == e.selected()[0].info.geometry);

        // the save point of the database
        const int source = panel->stores()[1].source;
        QTRY_COMPARE(editor->unsavedInStore(source), 4);  // edits, not objects
        panel->setCurrentItem(top);
        const auto save = [&] { return action(e.w, "Save database “mine”"); };
        QVERIFY(save()->isEnabled());
        save()->trigger();
        QVERIFY(editor->unsavedInStore(source) == 0 && !save()->isEnabled());
        e.key(Qt::Key_Delete);
        QTRY_COMPARE(editor->unsavedInStore(source), 1);
        onDialog("", [](QDialog* d) { button(d, "Revert")->click(); });
        action(e.w, "Revert “mine” to saved…")->trigger();
        QTRY_COMPARE(editor->unsavedInStore(source), 0);
        QTRY_COMPARE(layer().objects, 2);

        // structure
        QVERIFY(editor->createGroup(layer().key, "necrosis") && layer().groups.size() == 3 && editor->target() == layer().groups[2].key);
        QVERIFY(!editor->createGroup(layer().key, "tumour"));
        QVERIFY(editor->renameGroup(layer().groups[2].key, "debris") && layer().groups[2].name == "debris");
        QVERIFY(editor->renameLayer(layer().key, "regions") && layer().name == "regions");

        // copies and moves between databases are one step each
        e.click(180, 180);
        QCOMPARE(e.ids(), std::vector<int64_t>{5});
        const int debris = layer().groups[2].key;
        QVERIFY(editor->transfer({e.selected()[0].ref}, debris, false));
        QVERIFY(e.asked == 0 && e.selected()[0].ref.source == source && e.selected()[0].group == debris);
        QVERIFY(e.selected()[0].info.values.at("size") == 2.5 && *e.selected()[0].info.name == "cell 5");
        QTRY_COMPARE(layer().objects, 3);
        editor->undo();
        QTRY_COMPARE(layer().objects, 2);
        e.click(450, 450);
        QCOMPARE(e.ids(), std::vector<int64_t>{7});
        e.answer(true);  // moving takes it out of the read-only one, so out of its copy
        onDialog("moveSelected", [&](QDialog* d) {
            auto* to = d->findChild<QComboBox*>("toLayer");
            to->setCurrentIndex(to->findText("mine (database) / regions"));
            auto* group = d->findChild<QComboBox*>("toGroup");
            group->setCurrentIndex(group->findText("stroma"));
            d->findChild<QPushButton*>("move")->click();
        });
        // the question about the copy comes after the dialog
        action(e.w, "Copy or move selected to…")->trigger();
        QCOMPARE(e.asked, 1);
        QTRY_COMPARE(layer().objects, 3);
        QTRY_COMPARE(panel->layers()[0].objects, 2);
        QCOMPARE(e.selected().at(0).group, layer().groups[1].key);
        editor->undo();
        QTRY_COMPARE(layer().objects, 2);
        QTRY_COMPARE(panel->layers()[0].objects, 3);
        editor->redo();
        QTRY_COMPARE(layer().objects, 3);
        QTRY_COMPARE(panel->layers()[0].objects, 2);

        // everything of the read-only one with its edits, as a new database
        onDialog("saveAs", [&](QDialog* d) {
            d->findChild<QLineEdit*>("name")->setText("whole");
            button(d, "Save")->click();
        });
        panel->setCurrentItem(panel->topLevelItem(0));
        action(e.w, "Save “cells” as new database…")->trigger();
        QCOMPARE(panel->topLevelItemCount(), 3);
        QVERIFY(panel->topLevelItem(2)->text(0) == "whole (database)" && panel->stores()[2].own);
        QTRY_COMPARE(panel->layers().at(2).objects, 2);

        // deleting ends the history
        QVERIFY(editor->canUndo());
        QVERIFY(editor->removeGroup(layer().groups[1].key) && layer().groups.size() == 2);
        QTRY_COMPARE(layer().objects, 2);
        QVERIFY(!editor->canUndo() && !editor->canRedo());
        QVERIFY(editor->removeLayer(layer().key));
        QCOMPARE(panel->layers().size(), 2);
        // without its copy the layer of the store shows again
        QVERIFY(panel->layers()[0].editable && editor->removeLayer(panel->layers()[0].key));
        QVERIFY(panel->layers().size() == 2 && !panel->layers()[0].editable && panel->topLevelItem(0)->childCount() == 1);
        QTRY_COMPARE(panel->layers()[0].objects, 3);

        editor->close(source);
        QVERIFY(panel->topLevelItemCount() == 2 && panel->stores().size() == 2);
        // and again, as any other
        QVERIFY(e.w.openAnnotation(path.toStdString()) && panel->stores()[2].own);
    }

    void objectsAreListedAndReviewed() {
        Editing e;
        auto* list = e.w.list();
        auto* table = list->findChild<QTableView*>("objects");
        QCOMPARE(list->count(), 0);  // nothing is read while it is closed
        action(e.w, "Objects list")->trigger();
        QTRY_COMPARE(list->count(), 3);
        const auto text = [&](int row, int column) { return table->model()->index(row, column).data().toString(); };
        QVERIFY(text(0, 0) == "cell 5  (5)" && text(2, 1) == "b" && table->model()->columnCount() == 2);
        // by group, then by value
        auto *group = list->findChild<QComboBox*>("listGroup"), *attribute = list->findChild<QComboBox*>("listAttribute"), *test = list->findChild<QComboBox*>("listTest");
        const auto choose = [](QComboBox* box, int i) { box->setCurrentIndex(i), emit box->activated(i); };
        choose(group, 1);
        QTRY_COMPARE(list->count(), 2);
        choose(group, 0);
        QTRY_COMPARE(list->count(), 3);
        choose(attribute, attribute->findText("size"));
        QTRY_COMPARE(table->model()->columnCount(), 3);
        QCOMPARE(text(0, 2), QLocale().toString(2.5));
        auto* value = list->findChild<QLineEdit*>("listValue");
        choose(test, 1);
        value->setFocus();
        QTest::keyClicks(value, "2");
        QTest::keyClick(value, Qt::Key_Return);
        QTRY_COMPARE(list->count(), 1);
        choose(test, 0);
        QTRY_COMPARE(list->count(), 3);
        // step by step, with the slide following
        e.key(Qt::Key_F3);
        QCOMPARE(e.ids(), std::vector<int64_t>{5});
        e.key(Qt::Key_F3), e.key(Qt::Key_F3);
        QCOMPARE(e.ids(), std::vector<int64_t>{7});
        const auto v = e.w.canvas()->view();
        QVERIFY(std::abs(v.x + v.width / v.scale / 2 - 450) < 1 && std::abs(v.y + v.height / v.scale / 2 - 450) < 1);
        e.key(Qt::Key_F3);
        QCOMPARE(e.ids(), std::vector<int64_t>{7});
        e.key(Qt::Key_F3, Qt::ShiftModifier);
        QCOMPARE(e.ids(), std::vector<int64_t>{6});
        // deleting one goes on with the next
        e.answer(true);
        e.key(Qt::Key_Delete);
        QTRY_COMPARE(list->count(), 2);
        e.key(Qt::Key_F3);
        QCOMPARE(e.ids(), std::vector<int64_t>{7});
        // several in the table are several on the slide
        table->selectAll();
        QCOMPARE(e.ids().size(), 2);
        e.w.editor()->close(e.w.panel()->stores()[0].source);
        QTRY_COMPARE(list->count(), 0);
    }

    void overviewMapMovesTheSlide() {
        Editing e;
        auto* map = e.w.findChild<QWidget*>("overview");
        QVERIFY(map->isVisible() && map->height() == 192 && map->width() == 150);  // of 900 by 700, tall
        const auto zoom = e.w.canvas()->view().scale;
        QTest::mouseClick(map, Qt::LeftButton, {}, QPoint(map->width() / 2, map->height() / 2));
        const auto v = e.w.canvas()->view();
        QVERIFY(std::abs(v.x + v.width / v.scale / 2 - 350) < 8 && std::abs(v.y + v.height / v.scale / 2 - 450) < 8 && v.scale == zoom);
        QVERIFY(e.ids().empty());
        action(e.w, "Overview map")->trigger();
        QVERIFY(!map->isVisible());
        action(e.w, "Overview map")->trigger();
        QCOMPARE(cs::ScaleBar::roundLength(730), 500.);
        QCOMPARE(cs::ScaleBar::roundLength(0.21), 0.2);
        QCOMPARE(cs::ScaleBar::roundLength(100), 100.);
    }

    void measuringStoresNothing() {
        Editing e;
        e.key(Qt::Key_M);
        e.drag(300, 200, 400, 200);
        QVERIFY(!e.w.editor()->canUndo() && e.selected().empty() && e.asked == 0);
        QCOMPARE(cs::lengthText(100, 0.5), "50.0 µm");
        QCOMPARE(cs::lengthText(8000, 0.25), QLocale().toString(2.0, 'f', 3) + " mm");
        const auto shown = e.w.canvas()->grab().toImage();
        e.key(Qt::Key_Escape);
        QVERIFY(e.w.canvas()->grab().toImage() != shown);
        QCOMPARE(e.w.tools()->tool(), cs::Tools::Tool::Measure);
        e.key(Qt::Key_Escape);
    }

    void layersGoToMasksAndBack() {
        Editing e;
        auto* panel = e.w.panel();
        auto* masks = e.w.masks();
        QSignalSpy said(e.w.findChild<cs::AnnotationActions*>(), &cs::AnnotationActions::message);
        QFile file(e.store);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray before = file.readAll();
        auto* dock = e.w.findChild<QDockWidget*>("masks");
        QVERIFY(dock->isHidden() && masks->masks().empty() && !action(e.w, "Convert mask to annotations…")->isEnabled());

        // the edits that are not saved are in the mask: a fourth square
        e.answer(true);
        e.key(Qt::Key_R);
        e.drag(400, 200, 450, 250);
        QTRY_COMPARE(panel->layers()[0].objects, 4);
        e.key(Qt::Key_Escape);
        const auto layer = panel->layers()[0];
        onDialog("exportMask", [](QDialog* d) {
            QCOMPARE(d->findChild<QLineEdit*>("name")->text(), QString("cells"));
            d->findChild<QLineEdit*>("name")->setText("regions");
            QCOMPARE(d->findChild<QLabel*>("hint")->text(), QString("File: s.regions.map.zarr"));
            button(d, "Export")->click();
        });
        panel->setCurrentItem(panel->topLevelItem(0)->child(0));
        action(e.w, "Export layer “cells” as mask…")->trigger();
        QVERIFY(!said.isEmpty() && !said.last()[1].toBool());
        const QString path = e.dir.filePath("slides/s.regions.map.zarr");
        QVERIFY(QDir(path).exists());
        QVERIFY(!dock->isHidden());
        QCOMPARE(masks->masks().size(), 1);
        const auto map = masks->masks()[0].map;
        QCOMPARE(masks->masks()[0].name, "regions");
        QVERIFY(map->labels().size() == 2 && map->labels().at(1) == (cs::Label{"a", layer.groups[0].color.rgb()}));

        // drawn only where a label is ticked
        panel->showAll(false);
        auto* top = masks->topLevelItem(0);
        const auto colorAt = [&](double x, double y) { return e.w.canvas()->grab().toImage().pixelColor(e.at(x, y)); };
        const auto plain = colorAt(480, 480);
        QCOMPARE(top->checkState(0), Qt::Unchecked);
        top->child(1)->setCheckState(0, Qt::Checked);
        QCOMPARE(top->checkState(0), Qt::PartiallyChecked);
        QTRY_VERIFY(colorAt(480, 480) != plain);
        QVERIFY(colorAt(150, 150) == plain && colorAt(300, 300) == plain);
        top->setCheckState(0, Qt::Checked);
        QTRY_VERIFY(colorAt(150, 150) != plain);
        auto* slider = e.w.findChild<QSlider*>("maskOpacity");
        QCOMPARE(slider->value(), 50);
        slider->setValue(0);
        QCOMPARE(colorAt(150, 150), plain);

        // into a new database, with the names and colours of the labels
        onDialog("convertMask", [](QDialog* d) {
            auto* into = d->findChild<QComboBox*>("into");
            into->setCurrentIndex(into->findData(-1));
            QVERIFY(d->findChild<QLineEdit*>("folder")->isVisible());
            QCOMPARE(d->findChild<QLineEdit*>("layer")->text(), QString("regions"));
            button(d, "Convert")->click();
        });
        action(e.w, "Convert mask to annotations…")->trigger();
        QVERIFY2(!said.last()[1].toBool(), qPrintable(said.last()[0].toString()));
        QCOMPARE(panel->stores().size(), 2);
        const auto made = [&] { return panel->layers().back(); };
        QVERIFY(made().name == "regions" && made().groups.size() == 2 && made().groups[1].name == "b");
        QVERIFY(made().groups[0].color.rgb() == layer.groups[0].color.rgb() && made().groups[1].color.rgb() == layer.groups[1].color.rgb());
        QTRY_COMPARE(made().objects, 3);  // the small square lay inside another of its group

        // into the read-only one: the curation file takes it
        onDialog("convertMask", [](QDialog* d) {
            d->findChild<QComboBox*>("into")->setCurrentIndex(0);
            d->findChild<QLineEdit*>("layer")->setText("back");
            button(d, "Convert")->click();
        });
        masks->setCurrentItem(top);
        action(e.w, "Convert mask to annotations…")->trigger();
        QVERIFY2(!said.last()[1].toBool(), qPrintable(said.last()[0].toString()));
        QCOMPARE(panel->layers().size(), 3);
        QVERIFY(file.seek(0) && file.readAll() == before);

        // an existing mask is never replaced
        onDialog("exportMask", [](QDialog* d) {
            d->findChild<QLineEdit*>("name")->setText("regions");
            QVERIFY(!button(d, "Export")->isEnabled());
            d->reject();
        });
        panel->setCurrentItem(panel->topLevelItem(0)->child(0));
        action(e.w, "Export layer “cells” as mask…")->trigger();

        // found again with the slide, and refused with a slide of another size
        masks->close(masks->masks()[0].key);
        QVERIFY(masks->masks().empty());
        QVERIFY(e.w.openImage(e.dir.filePath("slides/s.zarr").toStdString()));
        QCOMPARE(masks->masks().size(), 1);
        QTemporaryDir other;
        const QString small = makeSlide(other.path());
        QFile meta(small + "/0/zarr.json");
        QVERIFY(meta.open(QIODevice::ReadOnly));
        const QByteArray text = meta.readAll().replace("[900,700,3]", "[900,600,3]");
        meta.close();
        QVERIFY(meta.open(QIODevice::WriteOnly | QIODevice::Truncate) && meta.write(text) > 0);
        meta.close();
        QVERIFY(e.w.openImage(small.toStdString()));
        QVERIFY(masks->masks().empty() && dock->isHidden());
        onDialog("", [](QDialog* d) { d->reject(); });
        QVERIFY(!e.w.openMask(path.toStdString()) && masks->masks().empty());
    }

    void zarrFolderIsChosenLikeAFile() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("slides/a.zarr/0"));
        const QString slides = dir.filePath("slides"), image = slides + "/a.zarr";
        for (const bool doubleClick : {true, false}) {
            cs::ImageDialog d(nullptr, slides);
            d.show();
            auto* list = d.findChild<QListView*>("listView");
            QVERIFY(list);
            QTRY_COMPARE(list->model()->rowCount(list->rootIndex()), 1);
            const auto at = list->visualRect(list->model()->index(0, 0, list->rootIndex())).center();
            QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, at);
            if (doubleClick) QTest::mouseDClick(list->viewport(), Qt::LeftButton, {}, at);
            else QMetaObject::invokeMethod(&d, "accept");
            QCOMPARE(d.result(), int(QDialog::Accepted));
            QCOMPARE(d.chosen(), image);
        }
    }
    void ordinaryFolderIsEntered() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("slides/a.zarr/0"));
        cs::ImageDialog d(nullptr, dir.path());
        d.show();
        d.selectFile(dir.filePath("slides"));
        QMetaObject::invokeMethod(&d, "accept");
        QVERIFY(d.isVisible());
        QCOMPARE(d.directory().path(), dir.filePath("slides"));
    }

private:
    QTemporaryDir settingsFolder_;
};

QTEST_MAIN(UiTests)
#include "ui_tests.moc"
