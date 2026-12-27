#pragma once
#include <QObject>
#include <map>
#include <optional>
#include <vector>

#include "ui/canvas.h"
#include "ui/editor.h"

namespace cs {

/// A distance in level-0 px for people: µm or mm where the size of a pixel is known.
QString lengthText(double pixels, std::optional<double> micronsPerPixel);

/// The mouse on the slide: selecting, changing shapes, drawing new ones. Also draws the
/// selection. Every tool leaves the wheel and the middle button to moving around.
class Tools : public QObject, public Interactor {
    Q_OBJECT
public:
    enum class Tool { Select, Shape, Polygon, Freehand, Rectangle, Ellipse, Line, Point, Measure };

    Tools(Canvas* canvas, AnnotationPanel* panel, Editor* editor, QObject* parent);

    Tool tool() const { return tool_; }
    void setTool(Tool tool);
    void setFilled(bool on) { filled_ = on; }  // clicks inside a polygon select it only then
    void clear();                              // the image was closed

    bool isDrawing() const { return !path_.empty(); }
    void finish();      // the polygon or line being drawn
    bool removeLast();  // its last vertex; false when nothing is being drawn
    void cancel();      // stops drawing, or else clears the selection

    bool press(Point at, Qt::KeyboardModifiers modifiers) override;
    void drag(Point at) override;
    void release() override;
    void click(Point at, Qt::KeyboardModifiers modifiers) override;
    bool doubleClick(Point at) override;
    void hover(Point at, Qt::KeyboardModifiers modifiers) override;
    QCursor cursor() const override;
    void paint(QPainter& painter, const View& view, double pixelRatio) override;

signals:
    void toolChanged();
    void drawingChanged();
    void hint(const QString& text);

private:
    struct Grip {  // what a press on a selected object takes hold of
        enum class Kind { None, Vertex, Edge, Inside } kind = Kind::None;
        ObjectRef object;
        size_t part = 0, at = 0;  // of an edge, its first vertex
        bool operator==(const Grip&) const = default;
    };
    double toImage(double screenPixels) const;
    Grip gripAt(Point at) const;
    void removeVertex(const Grip& grip);
    void update();
    void setPath(std::vector<Point> path);
    void create(Geometry geometry);
    bool byClicks() const { return tool_ == Tool::Polygon || tool_ == Tool::Line; }
    void paintMeasure(QPainter& p, const View& view, double ratio) const;

    Canvas* canvas_;
    AnnotationPanel* panel_;
    Editor* editor_;
    Tool tool_ = Tool::Select;
    bool filled_ = true;
    std::vector<Point> path_;  // of the shape being drawn
    Point from_, cursor_;
    std::optional<std::pair<Point, Point>> measured_;
    Grip hover_, held_;
    std::map<ObjectRef, Geometry> original_, working_;  // while objects are dragged
    bool changed_ = false, askFirst_ = false, dropClick_ = false;
};

}  // namespace cs
