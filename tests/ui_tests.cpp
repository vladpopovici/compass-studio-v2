// Tests of the windows; run with QT_QPA_PLATFORM=offscreen.
#include <QListView>
#include <QTemporaryDir>
#include <QTest>

#include <sqlite3.h>

#include <QAction>
#include <QCheckBox>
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
        QCOMPARE(w.panel()->topLevelItem(0)->text(0), "one");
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
