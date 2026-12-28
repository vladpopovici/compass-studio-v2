#pragma once
#include <QTextBrowser>
#include <QUrl>
#include <QWidget>
#include <vector>

class QLabel;
class QLineEdit;
class QListWidget;
class QToolButton;

namespace cs {

/// Shows one page of the user guide. Adds what Qt's Markdown lacks: links to headings
/// ("editing.md#undo", as on GitHub) and pictures no wider than the window. Links to
/// the web are not opened: the application makes no connections.
class HelpPage : public QTextBrowser {
    Q_OBJECT
public:
    explicit HelpPage(QWidget* parent = nullptr);

    /// The part of a link after "#", for a heading.
    static QString anchorOf(const QString& heading);

signals:
    void webLink(const QString& address);

protected:
    void doSetSource(const QUrl& url, QTextDocument::ResourceType type) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void prepare(const QUrl& url);
    void fitPictures();
};

/// The user guide, which is docs/user built into the program: pages at the left, the
/// chosen one at the right, and a search over all of them.
class HelpWindow : public QWidget {
    Q_OBJECT
public:
    struct Page {
        QString file, title;
    };
    struct Section {
        QString file, page, heading, text;
    };
    /// In the order of the list.
    static const std::vector<Page>& pages();
    /// Those with all the words, in their heading or text.
    static std::vector<Section> search(const QString& words);

    /// Opens "page.md" or "page.md#heading" in the window for help; from a dialog, in one
    /// that can be used while the dialog is open.
    static HelpWindow* open(const QString& topic);
    /// Names the page about a widget and what is in it.
    static void setTopic(QWidget* widget, const QString& topic);
    /// The page about a widget, or about what it is in; empty: none.
    static QString topicOf(const QWidget* widget);

    void show(const QString& topic);
    HelpPage* page() const { return page_; }

private:
    explicit HelpWindow(QWidget* parent);
    void list(const QString& words);

    QLineEdit* find_;
    QListWidget* list_;
    HelpPage* page_;
    QLabel* said_;
};

}  // namespace cs
