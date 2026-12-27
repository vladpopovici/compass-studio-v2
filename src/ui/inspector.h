#pragma once
#include <QScrollArea>
#include <optional>

#include "ui/editor.h"

namespace cs {

/// The panel on the right: the properties of the selected objects, editable.
class Inspector : public QScrollArea {
    Q_OBJECT
public:
    Inspector(AnnotationPanel* panel, Editor* editor, QWidget* parent = nullptr);
    void setMicronsPerPixel(std::optional<double> mpp);

private:
    void rebuild();
    QWidget* forAll();
    QWidget* forOne(const Editor::Selected& selected);
    QWidget* groupBox(const std::vector<ObjectRef>& objects, int layer, int group);
    QWidget* addRow(const std::vector<ObjectRef>& objects, const QString& tip);

    AnnotationPanel* panel_;
    Editor* editor_;
    std::optional<double> mpp_;
    QStringList names_;
    bool pending_ = false;
};

}  // namespace cs
