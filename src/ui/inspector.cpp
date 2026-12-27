#include "ui/inspector.h"

#include <QComboBox>
#include <QCompleter>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

#include "ui/icons.h"

namespace cs {
namespace {

constexpr size_t kMostShown = 50;  // one section each

QLabel* dim(const QString& text) {
    auto* l = new QLabel(text);
    l->setForegroundRole(QPalette::PlaceholderText);
    return l;
}
QLabel* value(const QString& text, const char* name = "") {
    auto* l = new QLabel(text);
    l->setObjectName(name);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->setWordWrap(true);
    return l;
}
QToolButton* button(const QIcon& icon, const QString& tip) {
    auto* b = new QToolButton;
    b->setIcon(icon);
    b->setAutoRaise(true);
    b->setToolTip(tip);
    b->setAccessibleName(tip);
    return b;
}
QString measure(double v) { return QLocale().toString(v, 'f', v < 10 ? 3 : v < 1000 ? 1 : 0); }
QFrame* line() {
    auto* f = new QFrame;
    f->setFixedHeight(1);
    f->setAutoFillBackground(true);
    f->setBackgroundRole(QPalette::Mid);
    return f;
}
QString plain(double v) { return QString::number(v, 'g', 7); }  // values are stored as 32-bit floats

/// A number typed by hand, with "." or the decimal sign of the locale.
std::optional<double> numberIn(const QString& text) {
    bool ok = false;
    double v = text.trimmed().toDouble(&ok);
    if (!ok) v = QLocale().toDouble(text.trimmed(), &ok);
    return ok && std::isfinite(v) ? std::optional(v) : std::nullopt;
}

}  // namespace

Inspector::Inspector(AnnotationPanel* panel, Editor* editor, QWidget* parent) : QScrollArea(parent), panel_(panel), editor_(editor) {
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // not at once: the change can come from one of the fields replaced here
    const auto later = [this] {
        if (std::exchange(pending_, true)) return;
        QTimer::singleShot(0, this, [this] {
            pending_ = false;
            rebuild();
        });
    };
    connect(editor_, &Editor::selectionChanged, this, later);
    rebuild();
}

void Inspector::setMicronsPerPixel(std::optional<double> mpp) {
    mpp_ = mpp;
    rebuild();
}

void Inspector::rebuild() {
    const auto& selection = editor_->selection();
    names_.clear();
    for (const auto& n : editor_->attributes()) names_ << n;
    auto* page = new QWidget;
    auto* column = new QVBoxLayout(page);
    if (selection.empty()) {
        auto* text = value(tr("Click an object to see its properties; Shift+click adds to the selection."), "nothing");
        text->setForegroundRole(QPalette::PlaceholderText);
        column->addWidget(text);
    }
    if (selection.size() > 1) column->addWidget(forAll());
    size_t shown = 0;
    for (const auto& s : selection) {
        if (shown == kMostShown) {
            column->addWidget(dim(tr("and %1 more").arg(selection.size() - shown)));
            break;
        }
        if (shown++ || selection.size() > 1) column->addWidget(line());
        column->addWidget(forOne(s));
    }
    column->addStretch();
    const int at = widget() ? verticalScrollBar()->value() : 0;
    if (auto* old = takeWidget()) old->hide(), old->deleteLater();
    setWidget(page);
    if (selection.size() == 1) page->layout()->activate(), verticalScrollBar()->setValue(at);
}

QWidget* Inspector::groupBox(const std::vector<ObjectRef>& objects, int layer, int group) {
    auto* box = new QComboBox;
    box->setObjectName("group");
    box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    if (group < 0) box->setPlaceholderText(tr("several"));
    const auto in = *panel_->layer(layer);
    for (const auto& g : in.groups) box->addItem(swatch(g.color), g.name, g.key);
    box->setCurrentIndex(box->findData(group));
    connect(box, &QComboBox::activated, this, [=, this] {
        // refused: back to what it was
        if (!editor_->setGroup(objects, box->currentData().toInt())) box->setCurrentIndex(box->findData(group));
    });
    return box;
}

QWidget* Inspector::addRow(const std::vector<ObjectRef>& objects, const QString& tip) {
    auto* row = new QWidget;
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    auto *name = new QLineEdit, *number = new QLineEdit;
    name->setObjectName("newName"), number->setObjectName("newValue");
    name->setPlaceholderText(tr("attribute")), number->setPlaceholderText(tr("value"));
    number->setAlignment(Qt::AlignRight);
    auto* completer = new QCompleter(names_, name);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    name->setCompleter(completer);
    auto* add = button(icon(Icon::Add), tip);
    add->setObjectName("add");
    add->setEnabled(false);
    const auto ready = [=] { return !name->text().trimmed().isEmpty() && numberIn(number->text()); };
    const auto store = [=, this] {
        if (ready()) editor_->setValue(objects, name->text().trimmed(), numberIn(number->text()));
    };
    for (auto* e : {name, number}) {
        connect(e, &QLineEdit::textChanged, add, [=] { add->setEnabled(ready()); });
        connect(e, &QLineEdit::returnPressed, this, store);
    }
    connect(add, &QToolButton::clicked, this, store);
    h->addWidget(name, 3), h->addWidget(number, 2), h->addWidget(add);
    return row;
}

QWidget* Inspector::forAll() {
    const auto& selection = editor_->selection();
    std::vector<ObjectRef> all;
    bool oneLayer = true, oneGroup = true;
    for (const auto& s : selection) {
        all.push_back(s.ref);
        oneLayer &= s.layer == selection[0].layer, oneGroup &= s.group == selection[0].group;
    }
    auto* box = new QWidget;
    box->setObjectName("all");
    auto* grid = new QGridLayout(box);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setColumnStretch(1, 1);
    auto* title = new QLabel(tr("All %1 selected").arg(selection.size()));
    QFont bold = title->font();
    bold.setBold(true);
    title->setFont(bold);
    grid->addWidget(title, 0, 0, 1, 2);
    if (oneLayer) {
        grid->addWidget(dim(tr("Group")), 1, 0);
        grid->addWidget(groupBox(all, selection[0].layer, oneGroup ? selection[0].group : -1), 1, 1);
    }
    grid->addWidget(addRow(all, tr("Set the attribute on all selected objects")), 2, 0, 1, 2);
    auto* remove = new QPushButton(icon(Icon::Delete), tr("Delete all"));
    connect(remove, &QPushButton::clicked, this, [this] { editor_->removeSelected(); });
    grid->addWidget(remove, 3, 0, 1, 2, Qt::AlignRight);
    return box;
}

QWidget* Inspector::forOne(const Editor::Selected& s) {
    const auto& o = s.info;
    const auto layer = *panel_->layer(s.layer);
    auto* box = new QWidget;
    box->setObjectName("object");
    auto* grid = new QGridLayout(box);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setColumnStretch(1, 1);
    int row = 0;

    auto* title = value(o.name && !o.name->empty() ? QString::fromStdString(*o.name) : QString("#%1").arg(o.id), "title");
    QFont bold = title->font();
    bold.setBold(true);
    title->setFont(bold);
    auto* leave = button(icon(Icon::Close), tr("Remove from the selection"));
    connect(leave, &QToolButton::clicked, this, [this, ref = s.ref] { editor_->deselect(ref); });
    grid->addWidget(title, row, 0, 1, 2);
    grid->addWidget(leave, row++, 2);

    const auto field = [&](const QString& name, QWidget* what) {
        grid->addWidget(dim(name), row, 0, Qt::AlignTop);
        grid->addWidget(what, row++, 1, 1, 2);
    };
    const bool polygon = o.geometry.type == Geometry::Type::Polygon, point = o.geometry.type == Geometry::Type::Point;
    field(tr("Id"), value(QString::number(o.id), "id"));
    field(tr("File"), value(layer.storeName));
    field(tr("Layer"), value(layer.editable && !editor_->isOwn(layer.source) ? tr("%1 (editable)").arg(layer.name) : layer.name, "layer"));
    field(tr("Group"), groupBox({s.ref}, s.layer, s.group));
    field(tr("Type"), value(polygon ? tr("polygon") : point ? tr("point") : tr("line")));
    const Point c = o.geometry.bounds().centre();
    const QLocale locale;
    QString where = tr("%1, %2 px").arg(locale.toString(c.x, 'f', 1), locale.toString(c.y, 'f', 1));
    if (mpp_) where += "\n" + tr("%1, %2 µm").arg(locale.toString(c.x * *mpp_, 'f', 1), locale.toString(c.y * *mpp_, 'f', 1));
    field(point ? tr("Position") : tr("Centre"), value(where));
    if (polygon) field(tr("Area"), value(mpp_ ? tr("%1 µm²").arg(measure(o.geometry.area() * *mpp_ * *mpp_)) : tr("%1 px²").arg(measure(o.geometry.area())), "area"));
    if (!point) field(polygon ? tr("Perimeter") : tr("Length"), value(mpp_ ? tr("%1 µm").arg(measure(o.geometry.length() * *mpp_)) : tr("%1 px").arg(measure(o.geometry.length())), "length"));

    auto* heading = new QLabel(tr("Attributes"));
    heading->setFont(bold);
    heading->setContentsMargins(0, 6, 0, 0);
    grid->addWidget(heading, row++, 0, 1, 3);
    if (o.values.empty()) grid->addWidget(dim(tr("none")), row++, 0, 1, 3);
    for (const auto& [name, v] : o.values) {
        const QString key = QString::fromStdString(name), was = plain(v);
        auto* label = dim(key);
        label->setToolTip(key);
        auto* edit = new QLineEdit(was);
        edit->setObjectName("value:" + key);
        edit->setAccessibleName(key);
        edit->setAlignment(Qt::AlignRight);
        edit->setCursorPosition(0);
        connect(edit, &QLineEdit::editingFinished, this, [=, this, ref = s.ref] {
            if (edit->text() == was) return;
            const auto now = numberIn(edit->text());
            const QString typed = edit->text();
            edit->setText(was);  // until it is stored; also stops a second call when the focus goes
            if (now && editor_->setValue({ref}, key, now)) edit->setText(typed);
        });
        auto* remove = button(icon(Icon::Close), tr("Remove %1").arg(key));
        connect(remove, &QToolButton::clicked, this, [=, this, ref = s.ref] { editor_->setValue({ref}, key, std::nullopt); });
        grid->addWidget(label, row, 0), grid->addWidget(edit, row, 1), grid->addWidget(remove, row++, 2);
    }
    grid->addWidget(addRow({s.ref}, tr("Add the attribute")), row++, 0, 1, 3);
    if (editor_->selection().size() == 1) {
        auto* remove = new QPushButton(icon(Icon::Delete), tr("Delete object"));
        remove->setObjectName("delete");
        connect(remove, &QPushButton::clicked, this, [this] { editor_->removeSelected(); });
        grid->addWidget(remove, row, 0, 1, 3, Qt::AlignRight);
    }
    return box;
}

}  // namespace cs
