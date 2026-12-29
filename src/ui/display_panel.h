#pragma once
#include <QWidget>

#include "render/scene.h"

class QAction;
class QSlider;

namespace cs {

/// The Display panel: how strongly the image, the masks and the annotations show, and whether
/// polygons are filled.
class DisplayPanel : public QWidget {
    Q_OBJECT
public:
    explicit DisplayPanel(QWidget* parent = nullptr);

    SceneStyle sceneStyle() const;
    /// Filled or outlines only; also for the menu.
    QAction* fillAction() const { return fill_; }

signals:
    void changed(const cs::SceneStyle& style);

private:
    QSlider *image_, *masks_, *annotations_;
    QAction* fill_;
};

}  // namespace cs
