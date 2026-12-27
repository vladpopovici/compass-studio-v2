#pragma once
#include <QToolBar>
#include <map>

#include "ui/tools.h"

class QAction;
class QComboBox;
class QMenu;

namespace cs {

/// The tool bar for editing, and the same actions for the Edit menu.
class EditBar : public QToolBar {
    Q_OBJECT
public:
    EditBar(AnnotationPanel* panel, Editor* editor, Tools* tools, QWidget* parent);
    void fill(QMenu* menu) const;
    /// Asks for the name and groups of a new layer; `layer` proposes the file.
    void newLayer(int layer = -1);
    void discardLayer(int layer);

private:
    void refresh();

    AnnotationPanel* panel_;
    Editor* editor_;
    Tools* tools_;
    std::map<Tools::Tool, QAction*> toolActions_;
    QAction *undo_, *redo_, *remove_, *clear_, *discard_, *newLayer_, *finish_;
    QComboBox *layer_, *group_;
};

}  // namespace cs
