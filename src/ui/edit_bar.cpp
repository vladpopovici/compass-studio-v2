#include "ui/edit_bar.h"

#include <QAction>
#include <QActionGroup>
#include <QComboBox>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>

#include "ui/icons.h"

namespace cs {

EditBar::EditBar(AnnotationPanel* panel, Editor* editor, Tools* tools, QWidget* parent)
    : QToolBar(tr("Editing"), parent), panel_(panel), editor_(editor), tools_(tools), layer_(new QComboBox), group_(new QComboBox) {
    setObjectName("editing");
    setMovable(false);
    setIconSize({20, 20});
    const auto make = [this](Icon which, const QString& text, const QList<QKeySequence>& keys, const QString& help) {
        auto* a = new QAction(icon(which), text, this);
        a->setShortcuts(keys);
        QString tip = "<b>" + QString(text).remove('&').remove("…") + "</b>";
        if (!keys.isEmpty()) tip += " (" + keys[0].toString(QKeySequence::NativeText) + ")";
        a->setToolTip(help.isEmpty() ? tip : tip + "<br>" + help);
        return a;
    };

    auto* group = new QActionGroup(this);
    const auto tool = [&](Tools::Tool t, Icon which, const QString& text, const char* key, const QString& help) {
        auto* a = make(which, text, {QKeySequence(key)}, help);
        a->setCheckable(true);
        a->setChecked(t == tools_->tool());
        group->addAction(a), addAction(a);
        connect(a, &QAction::triggered, this, [this, t] { tools_->setTool(t); });
        toolActions_[t] = a;
    };
    using T = Tools::Tool;
    tool(T::Select, Icon::Select, tr("&Select"), "V", tr("Click an object; Shift+click adds or removes one."));
    tool(T::Shape, Icon::Shape, tr("&Edit shapes"), "E", tr("Drag a vertex to move it, drag or click an edge to add one, Alt+click a vertex to remove it, drag inside, or Alt+drag anywhere on it, to move the selected objects."));
    addSeparator();
    tool(T::Polygon, Icon::Polygon, tr("&Polygon"), "P", tr("Click the vertices; double-click, Enter or a click on the first one finishes. Backspace removes the last one, Esc cancels."));
    tool(T::Freehand, Icon::Freehand, tr("&Freehand"), "D", tr("Draw the outline with the button held down."));
    tool(T::Rectangle, Icon::Rectangle, tr("&Rectangle"), "R", tr("Drag from corner to corner."));
    tool(T::Ellipse, Icon::Ellipse, tr("E&llipse"), "C", tr("Drag from corner to corner of its box."));

    tool(T::Line, Icon::Line, tr("Li&ne"), "L", tr("Click the vertices; double-click or Enter finishes. Backspace removes the last one, Esc cancels."));
    tool(T::Point, Icon::Point, tr("P&oint"), "X", tr("Click to place a point."));
    addSeparator();
    tool(T::Measure, Icon::Measure, tr("&Measure distance"), "M", tr("Drag from one place to another. Nothing is stored; Esc clears."));

    addSeparator();
    undo_ = make(Icon::Undo, tr("&Undo"), {QKeySequence("Ctrl+Z")}, {});
    redo_ = make(Icon::Redo, tr("Re&do"), {QKeySequence("Ctrl+Shift+Z"), QKeySequence("Ctrl+Y")}, {});
    remove_ = make(Icon::Delete, tr("&Delete selected"), {QKeySequence("Del"), QKeySequence("Backspace")}, {});
    clear_ = make(Icon::Close, tr("&Clear selection"), {QKeySequence("Esc")}, {});
    clear_->setIcon({});
    discard_ = new QAction(tr("Discard changes since opening…"), this);
    addAction(undo_), addAction(redo_), addAction(remove_);
    connect(undo_, &QAction::triggered, editor_, &Editor::undo);
    connect(redo_, &QAction::triggered, editor_, &Editor::redo);
    connect(remove_, &QAction::triggered, this, [this] {
        if (!tools_->removeLast()) editor_->removeSelected();
    });
    connect(clear_, &QAction::triggered, tools_, &Tools::cancel);
    connect(discard_, &QAction::triggered, this, [this] {
        QMessageBox ask(QMessageBox::Question, tr("Discard changes"),
                        tr("Revert your %n change(s) since this image was opened?", nullptr, editor_->sessionEdits()), QMessageBox::Cancel, this);
        ask.setInformativeText(tr("Redo brings them back. Changes by others are kept."));
        auto* yes = ask.addButton(tr("Discard"), QMessageBox::DestructiveRole);
        ask.exec();
        if (ask.clickedButton() == yes) editor_->discardSession();
    });
    // only while drawing: elsewhere the key belongs to the text fields
    finish_ = new QAction(this);
    finish_->setShortcuts({QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter)});
    connect(finish_, &QAction::triggered, tools_, &Tools::finish);
    parent->addAction(finish_), parent->addAction(clear_);

    addSeparator();
    auto* into = new QLabel(tr("New objects go into"));
    into->setContentsMargins(6, 0, 6, 0);
    addWidget(into);
    layer_->setObjectName("intoLayer"), group_->setObjectName("intoGroup");
    layer_->setMinimumWidth(190), group_->setMinimumWidth(130);
    layer_->setPlaceholderText(tr("no layer")), group_->setPlaceholderText(tr("no group"));
    layer_->setAccessibleName(tr("Layer for new objects")), group_->setAccessibleName(tr("Group for new objects"));
    addWidget(layer_), addWidget(group_);
    connect(layer_, &QComboBox::activated, this, [this] {
        if (const auto l = panel_->layer(layer_->currentData().toInt()); l && !l->groups.empty()) editor_->setTarget(l->groups[0].key);
    });
    connect(group_, &QComboBox::activated, this, [this] { editor_->setTarget(group_->currentData().toInt()); });

    connect(editor_, &Editor::changed, this, &EditBar::refresh);
    connect(editor_, &Editor::selectionChanged, this, &EditBar::refresh);
    connect(tools_, &Tools::drawingChanged, this, &EditBar::refresh);
    connect(tools_, &Tools::toolChanged, this, [this] { toolActions_.at(tools_->tool())->setChecked(true); });
    refresh();
}

void EditBar::fill(QMenu* menu) const {
    menu->addActions({undo_, redo_});
    menu->addSeparator();
    menu->addActions({remove_, clear_});
    menu->addSeparator();
    for (const auto& [t, a] : toolActions_) menu->addAction(a);
    menu->addSeparator();
    menu->addAction(discard_);
}

void EditBar::refresh() {
    const bool drawing = tools_->isDrawing();
    undo_->setEnabled(editor_->canUndo()), redo_->setEnabled(editor_->canRedo());
    remove_->setEnabled(drawing || !editor_->selection().empty());
    discard_->setEnabled(editor_->sessionEdits() > 0);
    finish_->setEnabled(drawing);
    const auto layers = panel_->layers();
    const auto target = panel_->layerOfGroup(editor_->target());
    layer_->clear(), group_->clear();
    const bool several = panel_->topLevelItemCount() > 1;
    for (const auto& l : layers) {
        if (l.groups.empty()) continue;
        QString text = l.editable && !editor_->isOwn(l.source) ? tr("%1 (editable)").arg(l.name) : l.name;
        if (several) text = l.storeName + " / " + text;
        layer_->addItem(text, l.key);
    }
    layer_->setCurrentIndex(target ? layer_->findData(target->key) : -1);
    if (target)
        for (const auto& g : target->groups) group_->addItem(swatch(g.color), g.name, g.key);
    group_->setCurrentIndex(group_->findData(editor_->target()));
    layer_->setEnabled(layer_->count() > 0), group_->setEnabled(group_->count() > 0);
}

}  // namespace cs
