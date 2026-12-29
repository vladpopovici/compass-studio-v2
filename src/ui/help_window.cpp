#include "ui/help_window.h"

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QRegularExpression>
#include <QShortcut>
#include <QSplitter>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextTable>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

namespace cs {
namespace {

const QString kFolder = "qrc:/help/";
constexpr const char* kTopic = "helpTopic";

/// As the page shows it: without the marks of Markdown.
QString plain(const QString& markdown) {
    QTextDocument d;
    d.setMarkdown(markdown);
    return d.toPlainText().remove(QChar::ObjectReplacementCharacter).simplified();
}

std::vector<HelpWindow::Section> readSections() {
    static const QRegularExpression heading("^#{1,6} +(.+?)\\s*$");
    std::vector<HelpWindow::Section> out;
    for (const auto& p : HelpWindow::pages()) {
        QFile f(":/help/" + p.file);
        if (!f.open(QIODevice::ReadOnly)) continue;
        QString text;
        bool code = false;
        const size_t first = out.size();
        const auto finish = [&] {
            if (out.size() > first) out.back().text = plain(text);
            text.clear();
        };
        for (const auto& line : QString::fromUtf8(f.readAll()).split('\n')) {
            if (line.startsWith("```")) code = !code;
            const auto m = code ? QRegularExpressionMatch() : heading.match(line);
            if (!m.hasMatch()) {
                text += line + "\n";
                continue;
            }
            finish();
            out.push_back({p.file, p.title, plain(m.captured(1)), {}});
        }
        finish();
    }
    return out;
}

}  // namespace

// -- a page

HelpPage::HelpPage(QWidget* parent) : QTextBrowser(parent) {
    setFrameShape(QFrame::NoFrame);
    document()->setDocumentMargin(18);
    // also after going back, which does not pass through doSetSource
    connect(this, &QTextBrowser::sourceChanged, this, &HelpPage::prepare);
}

QString HelpPage::anchorOf(const QString& heading) {
    static const QRegularExpression dropped("[^\\w\\- ]", QRegularExpression::UseUnicodePropertiesOption);
    return heading.toLower().remove(dropped).replace(' ', '-');
}

void HelpPage::doSetSource(const QUrl& url, QTextDocument::ResourceType type) {
    if (const QString s = url.scheme(); s.startsWith("http") || s == "mailto") return emit webLink(url.toString());
    QTextBrowser::doSetSource(url, type);
}

void HelpPage::prepare(const QUrl& url) {
    for (auto b = document()->begin(); b.isValid(); b = b.next()) {
        if (!b.blockFormat().headingLevel() || b.length() < 2) continue;
        QTextCursor c(b);
        c.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
        QTextCharFormat f;
        f.setAnchor(true);
        f.setAnchorNames({anchorOf(b.text())});
        c.mergeCharFormat(f);
    }
    for (auto* frame : document()->rootFrame()->childFrames()) {
        auto* table = qobject_cast<QTextTable*>(frame);
        if (!table) continue;
        auto f = table->format();
        f.setBorderBrush(palette().button().color().lighter(150));
        f.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
        f.setCellPadding(5);
        f.setBottomMargin(10);
        table->setFormat(f);
        // Qt joins empty cells next to each other
        for (int row = 0; row < table->rows(); ++row)
            for (int column = 0; column < table->columns(); ++column)
                if (table->cellAt(row, column).columnSpan() > 1) table->splitCell(row, column, 1, 1);
    }
    fitPictures();
    if (url.hasFragment()) scrollToAnchor(url.fragment());
}

void HelpPage::fitPictures() {
    const double most = viewport()->width() - 2 * document()->documentMargin() - 4;
    if (most < 50) return;
    for (auto b = document()->begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const auto piece = it.fragment();
            if (!piece.charFormat().isImageFormat()) continue;
            auto f = piece.charFormat().toImageFormat();
            const auto picture = loadResource(QTextDocument::ImageResource, source().resolved(QUrl(f.name())));
            const QImage image = QImage::fromData(picture.toByteArray());
            if (image.isNull()) continue;
            const double width = std::min(most, double(image.width()));
            if (f.width() == width) continue;
            f.setWidth(width), f.setHeight(width * image.height() / image.width());
            QTextCursor c(document());
            c.setPosition(piece.position());
            c.setPosition(piece.position() + piece.length(), QTextCursor::KeepAnchor);
            c.setCharFormat(f);
            break;  // the pieces of this paragraph are not valid any more; it has one picture
        }
}

void HelpPage::resizeEvent(QResizeEvent* e) {
    QTextBrowser::resizeEvent(e);
    fitPictures();
}

// -- the guide

const std::vector<HelpWindow::Page>& HelpWindow::pages() {
    static const std::vector<Page> all = [] {
        std::vector<Page> out;
        for (const char* file : {"index.md", "viewing.md", "annotations.md", "editing.md", "objects.md", "masks.md", "geojson.md", "reference.md", "problems.md", "whats-new.md"}) {
            QFile f(QString(":/help/") + file);
            QString title = file;
            if (f.open(QIODevice::ReadOnly)) title = QString::fromUtf8(f.readLine()).remove(0, 1).trimmed();
            out.push_back({file, title});
        }
        return out;
    }();
    return all;
}

std::vector<HelpWindow::Section> HelpWindow::search(const QString& words) {
    static const std::vector<Section> sections = readSections();
    const QStringList wanted = words.split(' ', Qt::SkipEmptyParts);
    std::vector<Section> out;
    if (wanted.isEmpty()) return out;
    for (const auto& s : sections) {
        const auto has = [&](const QString& w) { return s.heading.contains(w, Qt::CaseInsensitive) || s.text.contains(w, Qt::CaseInsensitive); };
        if (std::all_of(wanted.begin(), wanted.end(), has)) out.push_back(s);
    }
    // what a section is about comes before what it mentions
    std::stable_partition(out.begin(), out.end(), [&](const Section& s) {
        return std::all_of(wanted.begin(), wanted.end(), [&](const QString& w) { return s.heading.contains(w, Qt::CaseInsensitive); });
    });
    return out;
}

void HelpWindow::setTopic(QWidget* widget, const QString& topic) { widget->setProperty(kTopic, topic); }

QString HelpWindow::topicOf(const QWidget* widget) {
    for (; widget; widget = widget->parentWidget()) {
        if (const QString t = widget->property(kTopic).toString(); !t.isEmpty()) return t;
        if (widget->isWindow() && qobject_cast<const HelpWindow*>(widget)) break;
    }
    return {};
}

HelpWindow* HelpWindow::open(const QString& topic) {
    // a dialog blocks all windows but its own children
    static QPointer<HelpWindow> common;
    QWidget* dialog = QApplication::activeModalWidget();
    HelpWindow* own = dialog ? dialog->findChild<HelpWindow*>(Qt::FindDirectChildrenOnly) : common.data();
    if (!own) own = new HelpWindow(dialog);
    if (!dialog) common = own;
    own->show(topic);
    return own;
}

HelpWindow::HelpWindow(QWidget* parent) : QWidget(parent, Qt::Window), find_(new QLineEdit), list_(new QListWidget), page_(new HelpPage), said_(new QLabel) {
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_QuitOnClose, false);  // the program ends with its main window
    setWindowTitle(tr("Compass Studio user guide"));
    find_->setObjectName("find"), list_->setObjectName("pages"), said_->setObjectName("said");
    find_->setPlaceholderText(tr("Search the guide"));
    find_->setClearButtonEnabled(true);
    list_->setFrameShape(QFrame::NoFrame);
    list_->setWordWrap(true);
    const auto button = [this](Qt::ArrowType arrow, const QString& tip, const QKeySequence& key) {
        auto* b = new QToolButton;
        b->setArrowType(arrow);
        b->setAutoRaise(true);
        b->setEnabled(false);
        b->setToolTip(tip), b->setAccessibleName(tip);
        b->setShortcut(key);
        return b;
    };
    auto *back = button(Qt::LeftArrow, tr("Back"), QKeySequence("Alt+Left")), *forward = button(Qt::RightArrow, tr("Forward"), QKeySequence("Alt+Right"));
    connect(back, &QToolButton::clicked, page_, &QTextBrowser::backward);
    connect(forward, &QToolButton::clicked, page_, &QTextBrowser::forward);
    connect(page_, &QTextBrowser::backwardAvailable, back, &QWidget::setEnabled);
    connect(page_, &QTextBrowser::forwardAvailable, forward, &QWidget::setEnabled);

    auto* side = new QWidget;
    auto* left = new QVBoxLayout(side);
    left->setContentsMargins(8, 8, 8, 8);
    auto* top = new QHBoxLayout;
    top->addWidget(back), top->addWidget(forward), top->addWidget(find_, 1);
    left->addLayout(top), left->addWidget(list_, 1);
    said_->setWordWrap(true);
    said_->setForegroundRole(QPalette::PlaceholderText);
    said_->hide();
    left->addWidget(said_);
    auto* split = new QSplitter;
    split->addWidget(side), split->addWidget(page_);
    split->setStretchFactor(1, 1);
    split->setSizes({250, 750});
    auto* all = new QHBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->addWidget(split);
    resize(1000, 760);

    connect(find_, &QLineEdit::textChanged, this, &HelpWindow::list);
    connect(find_, &QLineEdit::returnPressed, this, [this] {
        if (list_->count()) list_->setCurrentRow(std::max(0, list_->currentRow()));
    });
    connect(list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (item) page_->setSource(QUrl(kFolder + item->data(Qt::UserRole).toString()));
    });
    connect(page_, &QTextBrowser::sourceChanged, this, [this](const QUrl& url) {
        said_->hide();
        if (!find_->text().trimmed().isEmpty()) return;
        const QSignalBlocker quiet(list_);
        for (int i = 0; i < list_->count(); ++i)
            if (list_->item(i)->data(Qt::UserRole).toString() == url.fileName()) list_->setCurrentRow(i);
    });
    connect(page_, &HelpPage::webLink, this, [this](const QString& address) {
        QApplication::clipboard()->setText(address);
        said_->setText(tr("Copied %1. Paste it into a web browser: this application makes no network connections.").arg(address));
        said_->show();
    });
    auto* search = new QShortcut(QKeySequence::Find, this);
    connect(search, &QShortcut::activated, find_, [this] { find_->setFocus(), find_->selectAll(); });
    auto* leave = new QShortcut(QKeySequence("Esc"), this);
    connect(leave, &QShortcut::activated, this, [this] { find_->text().isEmpty() ? void(close()) : find_->clear(); });
    list({});
}

void HelpWindow::list(const QString& words) {
    const QSignalBlocker quiet(list_);
    list_->clear();
    const auto add = [this](const QString& text, const QString& topic) {
        auto* item = new QListWidgetItem(text, list_);
        item->setData(Qt::UserRole, topic);
    };
    if (words.trimmed().isEmpty()) {
        for (const auto& p : pages()) {
            add(p.title, p.file);
            if (page_->source().fileName() == p.file) list_->setCurrentRow(list_->count() - 1);
        }
        return;
    }
    for (const auto& s : search(words)) add(s.heading == s.page ? s.page : s.page + ": " + s.heading, s.file + "#" + HelpPage::anchorOf(s.heading));
    if (list_->count()) return;
    add(tr("Nothing found"), {});
    list_->item(0)->setFlags(Qt::NoItemFlags);
}

void HelpWindow::show(const QString& topic) {
    find_->clear();
    page_->setSource(QUrl(kFolder + (topic.isEmpty() ? pages()[0].file : topic)));
    if (isMinimized()) showNormal();
    QWidget::show();
    raise();
    activateWindow();
}

}  // namespace cs
