// Tests of the windows; run with QT_QPA_PLATFORM=offscreen.
#include <QListView>
#include <QTemporaryDir>
#include <QTest>

#include "ui/image_dialog.h"

class UiTests : public QObject {
    Q_OBJECT
private slots:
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
};

QTEST_MAIN(UiTests)
#include "ui_tests.moc"
