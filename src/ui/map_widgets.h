#pragma once
#include <QElapsedTimer>
#include <QImage>
#include <QThreadPool>
#include <QTimer>
#include <QWidget>
#include <memory>

#include "ui/canvas.h"

namespace cs {

/// The whole slide in a corner of the canvas, with a frame around what is shown;
/// a click or drag moves there.
class OverviewMap : public QWidget {
    Q_OBJECT
public:
    explicit OverviewMap(Canvas* canvas);
    ~OverviewMap() override;
    void setImage(std::shared_ptr<const ZarrPyramid> image);
    void place();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;

private:
    void go(QPointF position);
    double factor() const;  // widget px per level-0 px

    Canvas* canvas_;
    int imageWidth_ = 0, imageHeight_ = 0;
    QImage picture_;
    int loading_ = 0;  // counts the images, to drop the picture of an earlier one
    QTimer later_;
    QElapsedTimer last_;
    QThreadPool worker_;
};

/// A bar of a round length.
class ScaleBar : public QWidget {
    Q_OBJECT
public:
    explicit ScaleBar(Canvas* canvas);
    void place();
    /// The longest 1, 2 or 5 times a power of ten that is at most `most`.
    static double roundLength(double most);

protected:
    void paintEvent(QPaintEvent*) override;

private:
    Canvas* canvas_;
    double scale_ = 0;
};

}  // namespace cs
