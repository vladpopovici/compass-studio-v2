// Whether the guides in docs/ still match the application; run with QT_QPA_PLATFORM=offscreen.
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCommandLineParser>
#include <QDirIterator>
#include <QDockWidget>
#include <QImage>
#include <QListWidget>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTimer>
#include <set>

#include "app/command_line.h"
#include "ui/help_window.h"
#include "ui/main_window.h"
#include "ui/settings_dialog.h"
#include "ui/theme.h"

namespace {

const QString kDocs = SOURCE_FOLDER "/docs";

QString read(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

QStringList inCode(const QString& cell) {
    static const QRegularExpression code("`([^`]+)`");
    QStringList out;
    for (const auto& m : code.globalMatch(cell)) out << m.captured(1);
    return out;
}

/// The cells of the table rows below a heading, without the title row.
QList<QStringList> rowsUnder(const QString& page, const QString& heading) {
    QList<QStringList> out;
    bool in = false, body = false;
    for (QString line : page.split('\n')) {
        if (line.startsWith("#")) in = line.remove(QRegularExpression("^#+ *")).trimmed() == heading, body = false;
        else if (!in || !line.startsWith("|")) continue;
        else if (line.startsWith("|---")) body = true;
        else if (body) {
            QStringList cells;
            for (const auto& c : line.mid(1).split('|')) cells << c.trimmed();
            out << cells;
        }
    }
    return out;
}

/// "File: Open… [Ctrl+O]"
QString described(const QString& menu, const QString& command, const QStringList& keys) {
    return menu + ": " + command + " [" + keys.join(" ") + "]";
}

QString menuText(QString text) { return text.remove('&'); }

std::set<QString> headingsOf(const QString& page) {
    static const QRegularExpression heading("^#{1,6} +(.+?)\\s*$");
    std::set<QString> out;
    bool code = false;
    for (const auto& line : page.split('\n')) {
        if (line.startsWith("```")) code = !code;
        else if (const auto m = heading.match(line); !code && m.hasMatch()) out.insert(cs::HelpPage::anchorOf(m.captured(1).remove('`')));
    }
    return out;
}

/// Compares two sets and names what is on one side only.
#define SAME(documented, real)                                                                  \
    do {                                                                                        \
        QStringList wrong;                                                                      \
        for (const auto& d : documented)                                                        \
            if (!real.contains(d)) wrong << "only in the guide: " + d;                          \
        for (const auto& r : real)                                                              \
            if (!documented.contains(r)) wrong << "missing in the guide: " + r;                 \
        QVERIFY2(wrong.isEmpty(), qPrintable("docs/user/reference.md\n  " + wrong.join("\n  "))); \
    } while (false)

}  // namespace

class DocsTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QVERIFY(folder_.isValid());
        cs::applyTheme(*qApp);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder_.path());
        QCoreApplication::setOrganizationName("test");
        QCoreApplication::setApplicationName("test");
    }

    void commandsAndKeysAreInTheReference() {
        cs::MainWindow w({}, "");
        std::set<QString> real, documented;
        QStringList menus;
        for (auto* bar : {w.menuBar(), qobject_cast<QMenuBar*>(w.menuBar()->cornerWidget())}) {
            QVERIFY(bar);
            for (auto* top : bar->actions()) {
                if (!top->menu()) continue;
                const QString menu = menuText(top->text());
                menus << menu;
                for (auto* a : top->menu()->actions()) {
                    if (a->isSeparator()) continue;
                    QStringList keys;
                    for (const auto& k : a->shortcuts()) keys << k.toString();
                    real.insert(described(menu, menuText(a->text()), keys));
                }
            }
        }
        QVERIFY(menus.size() >= 5 && real.size() > 40);
        const QString page = read(kDocs + "/user/reference.md");
        for (const auto& menu : menus)
            for (const auto& row : rowsUnder(page, menu + " menu")) documented.insert(described(menu, row[0], inCode(row[1])));
        SAME(documented, real);
    }

    void optionsAreInTheReference() {
        QCommandLineParser args;
        cs::addOptions(args);
        std::set<QString> real, documented;
        static const QRegularExpression option("--([a-z][a-z-]+)");
        for (const auto& m : option.globalMatch(args.helpText())) real.insert(m.captured(1));
        real.erase("help-all");  // Qt's own; lists the same options and those of Qt
        for (const auto& row : rowsUnder(read(kDocs + "/user/reference.md"), "Command line"))
            for (const auto& m : option.globalMatch(row[0])) documented.insert(m.captured(1));
        QVERIFY(real.contains("bench"));
        SAME(documented, real);
    }

    /// Links and pictures of all documents, and the pages of the guide in the application.
    void linksAndPicturesExist() {
        static const QRegularExpression link("(!?)\\[[^\\]]*\\]\\(([^)\\s]+)\\)");
        QStringList files{SOURCE_FOLDER "/README.md"}, wrong;
        for (QDirIterator it(kDocs, {"*.md"}, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) files << it.next();
        QVERIFY(files.size() > 10);
        const QString web = "https://github.com/vladpopovici/compass-studio-v2/blob/main/";
        for (const auto& file : files) {
            const bool guide = file.startsWith(kDocs + "/user/");
            for (const auto& m : link.globalMatch(read(file).replace(QRegularExpression("\\]\\s*\\n\\s*\\("), "](").replace('\n', ' '))) {
                QString to = m.captured(2);
                const auto bad = [&](const char* why) { wrong << QString("%1: %2 %3").arg(QDir(SOURCE_FOLDER).relativeFilePath(file), to, why); };
                const bool ours = to.startsWith(web);
                if (to.startsWith("http") && !ours) continue;
                const QString path = to.section('#', 0, 0), heading = to.section('#', 1);
                const QString target = ours ? QString(SOURCE_FOLDER "/") + path.mid(web.size()) : path.isEmpty() ? file : QDir::cleanPath(QFileInfo(file).path() + "/" + path);
                if (!QFileInfo::exists(target)) bad("does not exist");
                else if (guide && !ours && !target.startsWith(kDocs + "/user/")) bad("is not in the application: link to it on GitHub");
                else if (!heading.isEmpty() && !headingsOf(read(target)).contains(heading)) bad("has no such heading");
            }
        }
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join("\n")));
    }

    void everyPageIsInTheApplication() {
        std::set<QString> listed, there;
        for (const auto& p : cs::HelpWindow::pages()) listed.insert(p.file);
        for (const auto& f : QDir(kDocs + "/user").entryList({"*.md"})) there.insert(f);
        QCOMPARE(listed, there);
        for (const auto& f : there) QCOMPARE(read(":/help/" + f), read(kDocs + "/user/" + f));
        auto* help = cs::HelpWindow::open("index.md");
        for (const auto& f : listed) {
            help->show(f);
            QVERIFY(help->page()->document()->characterCount() > 200);
            int pictures = 0;
            const int most = help->page()->viewport()->width();
            for (auto b = help->page()->document()->begin(); b.isValid(); b = b.next())
                for (auto it = b.begin(); !it.atEnd(); ++it)
                    if (const auto image = it.fragment().charFormat().toImageFormat(); image.isValid()) {
                        ++pictures;
                        QVERIFY2(image.width() > 50 && image.width() <= most, qPrintable(f + ": " + image.name()));
                    }
            QCOMPARE(pictures, read(kDocs + "/user/" + f).count("!["));
        }
        delete help;
    }

    /// Every page that a widget or dialog names, as written in the source.
    void topicsExist() {
        static const QRegularExpression topic("\"([a-z-]+\\.md)(?:#([a-z0-9-]+))?\"");
        int n = 0;
        for (QDirIterator it(SOURCE_FOLDER "/src/ui", {"*.cpp"}, QDir::Files); it.hasNext();) {
            const QString file = it.next();
            for (const auto& m : topic.globalMatch(read(file))) {
                const QString page = read(kDocs + "/user/" + m.captured(1));
                QVERIFY2(!page.isEmpty(), qPrintable(file + ": " + m.captured()));
                if (!m.captured(2).isEmpty()) QVERIFY2(headingsOf(page).contains(m.captured(2)), qPrintable(file + ": " + m.captured()));
                ++n;
            }
        }
        QVERIFY(n > 15);
    }

    void linksGoToHeadingsAndBack() {
        auto* help = cs::HelpWindow::open("geojson.md");
        QVERIFY(QTest::qWaitForWindowExposed(help));
        auto* page = help->page();
        auto* bar = page->verticalScrollBar();
        QCOMPARE(bar->value(), 0);
        // a click on "Editable and read-only"
        QTextCursor c = page->document()->find("Editable and read-only");
        QVERIFY(!c.isNull());
        page->setTextCursor(c), page->ensureCursorVisible();
        c.setPosition(c.position() - 3);
        QTest::mouseClick(page->viewport(), Qt::LeftButton, {}, page->cursorRect(c).center());
        QCOMPARE(page->source().toString(), QString("qrc:/help/annotations.md#editable-and-read-only"));
        QTRY_VERIFY(bar->value() > 300);
        page->backward();
        QCOMPARE(page->source().fileName(), QString("geojson.md"));
        help->show("editing.md");
        QCOMPARE(bar->value(), 0);
        help->show("editing.md#undo-and-redo");
        QTRY_VERIFY(bar->value() > 300);
        help->show("viewing.md"), page->backward();  // the headings of a page gone back to
        help->show("editing.md#drawing");
        QTRY_VERIFY(bar->value() > 100);
        auto* list = help->findChild<QListWidget*>("pages");
        QCOMPARE(list->currentItem()->text(), QString("Drawing and editing"));
        // the web is not opened
        page->setSource(QUrl("https://example.org/a"));
        QCOMPARE(help->page()->source().fileName(), QString("editing.md"));
        QCOMPARE(QApplication::clipboard()->text(), QString("https://example.org/a"));
        delete help;
    }

    void theGuideIsSearched() {
        QVERIFY(cs::HelpWindow::search("").empty());
        QVERIFY(cs::HelpWindow::search("xyzzy").empty());
        const auto found = cs::HelpWindow::search("scale bar");
        QVERIFY(found.size() > 1);
        QCOMPARE(found[0].heading, QString("Overview map and scale bar"));
        auto* help = cs::HelpWindow::open("index.md");
        auto* find = help->findChild<QLineEdit*>("find");
        auto* list = help->findChild<QListWidget*>("pages");
        QCOMPARE(size_t(list->count()), cs::HelpWindow::pages().size());
        find->setText("scale bar");
        QCOMPARE(size_t(list->count()), found.size());
        list->setCurrentRow(0);
        QCOMPARE(help->page()->source().fileName(), QString("viewing.md"));
        find->clear();
        QCOMPARE(list->currentItem()->text(), QString("Looking at a slide"));
        delete help;
    }

    void f1OpensThePageAboutWhatIsInUse() {
        cs::MainWindow w({}, "");
        w.show();
        w.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&w));
        const auto shown = [&](QWidget* in) {
            w.activateWindow();
            if (!QTest::qWaitForWindowActive(&w)) return QString("no window");
            if (in) in->setFocus();
            else if (auto* f = QApplication::focusWidget()) f->clearFocus();
            QTest::keyClick(&w, Qt::Key_F1);
            auto* help = qobject_cast<cs::HelpWindow*>(QApplication::activeWindow());
            for (auto* x : QApplication::topLevelWidgets())
                if (!help) help = qobject_cast<cs::HelpWindow*>(x);
            return help ? help->page()->source().toString().section('/', -1) : QString("nothing");
        };
        QCOMPARE(shown(nullptr), QString("index.md"));
        QCOMPARE(shown(w.panel()), QString("annotations.md"));
        w.findChild<QDockWidget*>("objectList")->show();
        QCOMPARE(shown(w.findChild<QWidget*>("objects")), QString("objects.md"));
        w.tools()->setTool(cs::Tools::Tool::Polygon);
        QCOMPARE(shown(nullptr), QString("editing.md#drawing"));

        // from a dialog, in a window that the dialog does not block
        cs::SettingsDialog d({}, "", &w);
        QString page;
        bool usable = false;
        QTimer::singleShot(50, &d, [&] {
            QTest::keyClick(d.findChild<QWidget*>("drawing"), Qt::Key_F1);
            if (auto* help = d.findChild<cs::HelpWindow*>()) {
                page = help->page()->source().toString().section('/', -1);
                usable = help->isVisible() && help->isWindow();
            }
            d.reject();
        });
        d.exec();
        QCOMPARE(page, QString("reference.md#settings"));
        QVERIFY(usable);
    }

private:
    QTemporaryDir folder_;
};

QTEST_MAIN(DocsTests)
#include "docs_tests.moc"
