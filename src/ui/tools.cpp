#include "ui/tools.h"

#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <limits>

namespace cs {
namespace {

constexpr size_t kMostHandles = 1500;  // more would hide the shape
constexpr size_t kMostObjects = 50;    // whose shapes can be changed together

/// The part of a segment inside a rectangle.
bool clip(const QRectF& r, QPointF& a, QPointF& b) {
    double t0 = 0, t1 = 1;
    const QPointF d = b - a;
    const auto side = [&](double p, double q) {
        if (p == 0) return q >= 0;
        const double t = q / p;
        if (p < 0) t0 = std::max(t0, t);
        else t1 = std::min(t1, t);
        return t0 <= t1;
    };
    if (!side(-d.x(), a.x() - r.left()) || !side(d.x(), r.right() - a.x()) || !side(-d.y(), a.y() - r.top()) || !side(d.y(), r.bottom() - a.y())) return false;
    b = a + t1 * d, a += t0 * d;
    return true;
}

struct Projection {
    double x, y, scale;  // screen points per level-0 px
    QRectF shown;
    QPointF operator()(Point p) const { return {(p.x - x) * scale, (p.y - y) * scale}; }

    /// Only what is in the picture, without vertices too close to see.
    void add(QPainterPath& path, const std::vector<Point>& line) const {
        if (line.empty()) return;
        QPointF last = (*this)(line[0]), end(std::numeric_limits<double>::quiet_NaN(), 0);
        for (size_t i = 1; i < line.size(); ++i) {
            const QPointF p = (*this)(line[i]);
            if (i + 1 < line.size() && (p - last).manhattanLength() < 0.7) continue;
            QPointF a = last, b = p;
            if (clip(shown, a, b)) {
                if (a != end) path.moveTo(a);
                path.lineTo(b);
                end = b;
            }
            last = p;
        }
    }
};

std::vector<Point> rectangle(Point a, Point b) { return {a, {b.x, a.y}, b, {a.x, b.y}, a}; }

/// Vertices of a part that can be moved: the last of a ring is its first.
size_t movable(const Geometry& g, size_t part) { return g.parts[part].size() - (g.type == Geometry::Type::Polygon); }

bool overlaps(const Geometry::Bounds& b, const View& v) { return b.x1 >= v.x && b.x0 <= v.right() && b.y1 >= v.y && b.y0 <= v.bottom(); }

}  // namespace

Tools::Tools(Canvas* canvas, AnnotationPanel* panel, Editor* editor, QObject* parent) : QObject(parent), canvas_(canvas), panel_(panel), editor_(editor) {
    canvas_->setInteractor(this);
    connect(editor_, &Editor::selectionChanged, this, [this] {
        hover_ = {};
        update();
    });
}

double Tools::toImage(double screenPixels) const { return screenPixels * canvas_->devicePixelRatioF() / canvas_->view().scale; }

void Tools::update() {
    canvas_->setOverlayVisible(!editor_->selection().empty() || !path_.empty() || measured_);
    canvas_->updateOverlay();
    canvas_->updateCursor();
}

void Tools::setTool(Tool tool) {
    if (tool == tool_) return;
    tool_ = tool;
    hover_ = {};
    measured_.reset();
    setPath({});
    emit toolChanged();
    if (tool == Tool::Shape && editor_->selection().size() > kMostObjects)
        emit hint(tr("Shapes can be changed for up to %1 selected objects").arg(kMostObjects));
}

void Tools::clear() {
    hover_ = held_ = {};
    original_.clear(), working_.clear();
    measured_.reset();
    setPath({});
}

void Tools::setPath(std::vector<Point> path) {
    const bool was = isDrawing();
    path_ = std::move(path);
    update();
    if (was != isDrawing()) emit drawingChanged();
}

void Tools::cancel() {
    if (isDrawing()) setPath({});
    else if (measured_) measured_.reset(), update();
    else editor_->select({});
}

bool Tools::removeLast() {
    if (!isDrawing()) return false;
    path_.pop_back();
    setPath(path_);
    if (path_.empty()) emit drawingChanged();
    return true;
}

void Tools::finish() {
    if (!byClicks() || path_.empty()) return;
    const size_t least = tool_ == Tool::Line ? 2 : 3;
    // the second click of a double click can land beside the first
    if (path_.size() > least && std::hypot(path_.back().x - path_[path_.size() - 2].x, path_.back().y - path_[path_.size() - 2].y) < toImage(4)) path_.pop_back();
    if (path_.size() < least) return emit hint(tool_ == Tool::Line ? tr("A line needs at least two vertices") : tr("A polygon needs at least three vertices"));
    create({tool_ == Tool::Line ? Geometry::Type::Line : Geometry::Type::Polygon, {path_}});
}

void Tools::create(Geometry geometry) {
    // left on screen until stored, and after a refusal so that a polygon can be corrected
    if (editor_->create(clean(geometry)) || !byClicks()) setPath({});
}

// -- changing shapes

Tools::Grip Tools::gripAt(Point at) const {
    Grip best;
    if (tool_ != Tool::Shape || editor_->selection().size() > kMostObjects) return best;
    const double reach = toImage(7);
    double nearest = reach;
    for (const auto& s : editor_->selection()) {
        const auto& g = s.info.geometry;
        if (g.type == Geometry::Type::Point) {
            const auto& p = g.parts[0][0];
            if (const double d = std::hypot(p.x - at.x, p.y - at.y); d < nearest) nearest = d, best = {Grip::Kind::Inside, s.ref, 0, 0};
            continue;
        }
        const auto b = g.bounds();
        if (at.x < b.x0 - reach || at.x > b.x1 + reach || at.y < b.y0 - reach || at.y > b.y1 + reach) continue;
        // a vertex first, then an edge
        for (size_t p = 0; p < g.parts.size(); ++p)
            for (size_t i = 0; i < movable(g, p); ++i)
                if (const double d = std::hypot(g.parts[p][i].x - at.x, g.parts[p][i].y - at.y); d < nearest) nearest = d, best = {Grip::Kind::Vertex, s.ref, p, i};
        if (best.kind == Grip::Kind::Vertex) continue;
        double edge = toImage(5);
        for (size_t p = 0; p < g.parts.size(); ++p)
            for (size_t i = 0; i + 1 < g.parts[p].size(); ++i)
                if (const double d = distanceToSegment(at, g.parts[p][i], g.parts[p][i + 1]); d < edge) edge = d, best = {Grip::Kind::Edge, s.ref, p, i};
        if (best.kind == Grip::Kind::None && inside(g, at)) best = {Grip::Kind::Inside, s.ref, 0, 0};
    }
    return best;
}

void Tools::removeVertex(const Grip& grip) {
    for (const auto& s : editor_->selection()) {
        if (s.ref != grip.object) continue;
        Geometry g = s.info.geometry;
        auto& ring = g.parts[grip.part];
        if (g.type == Geometry::Type::Line) {
            if (ring.size() < 3) return emit hint(tr("A line needs at least two vertices"));
            ring.erase(ring.begin() + ptrdiff_t(grip.at));
        } else if (ring.size() > 4) {
            ring.pop_back();
            ring.erase(ring.begin() + ptrdiff_t(grip.at));
            ring.push_back(ring.front());
        } else if (grip.part > 0) {
            g.parts.erase(g.parts.begin() + ptrdiff_t(grip.part));  // a hole with less than three vertices is none
        } else {
            return emit hint(tr("A polygon needs at least three vertices"));
        }
        // a copy, as the selection is replaced on the way
        const std::vector<std::pair<ObjectRef, Geometry>> shapes{{s.ref, std::move(g)}};
        editor_->reshape(shapes);
        return;
    }
}

bool Tools::press(Point at, Qt::KeyboardModifiers modifiers) {
    from_ = cursor_ = at;
    dropClick_ = false;
    if (tool_ == Tool::Freehand || tool_ == Tool::Rectangle || tool_ == Tool::Ellipse || tool_ == Tool::Measure) return true;
    if (tool_ != Tool::Shape || (modifiers & Qt::ShiftModifier)) return false;
    held_ = gripAt(at);
    if (held_.kind == Grip::Kind::None) return false;
    askFirst_ = changed_ = false;
    original_.clear(), working_.clear();
    if (modifiers & Qt::AltModifier) held_.kind = Grip::Kind::Inside;  // a line has no inside to drag
    for (const auto& s : editor_->selection()) {
        if (s.ref != held_.object && held_.kind != Grip::Kind::Inside) continue;
        if (!panel_->layer(s.layer)->editable) askFirst_ = true;
        original_[s.ref] = s.info.geometry;
    }
    return true;
}

void Tools::drag(Point at) {
    cursor_ = at;
    if (tool_ == Tool::Measure) {
        measured_ = {from_, at};
        return update();
    }
    if (tool_ == Tool::Freehand) {
        if (path_.empty()) path_.push_back(from_);
        if (std::hypot(at.x - path_.back().x, at.y - path_.back().y) >= toImage(1)) path_.push_back(at);
        return setPath(path_);
    }
    if (tool_ == Tool::Rectangle || tool_ == Tool::Ellipse) return setPath(tool_ == Tool::Ellipse ? ellipseInBox(from_, at) : rectangle(from_, at));
    if (held_.kind == Grip::Kind::None || original_.empty() || askFirst_) return;
    if (!changed_) {
        changed_ = true;
        std::set<ObjectRef> lifted;
        for (const auto& [ref, g] : original_) lifted.insert(ref);
        panel_->setLifted(std::move(lifted));
    }
    working_ = original_;
    const Point by{at.x - from_.x, at.y - from_.y};
    if (held_.kind == Grip::Kind::Inside) {
        for (auto& [ref, g] : working_)
            for (auto& part : g.parts)
                for (auto& p : part) p.x += by.x, p.y += by.y;
    } else {
        auto& ring = working_.at(held_.object).parts[held_.part];
        if (held_.kind == Grip::Kind::Edge) {
            ring.insert(ring.begin() + ptrdiff_t(held_.at) + 1, at);
        } else {
            ring[held_.at] = {ring[held_.at].x + by.x, ring[held_.at].y + by.y};
            if (held_.at == 0 && working_.at(held_.object).type == Geometry::Type::Polygon) ring.back() = ring[0];
        }
    }
    update();
}

void Tools::release() {
    if (tool_ == Tool::Freehand || tool_ == Tool::Rectangle || tool_ == Tool::Ellipse) {
        if (path_.empty()) return;
        auto ring = path_;
        if (ring.front() != ring.back()) ring.push_back(ring.front());
        // the hand gives far more vertices than the shape has
        if (tool_ == Tool::Freehand) ring = simplifyRing(ring, std::max(0.25, toImage(1)));
        return create({Geometry::Type::Polygon, {std::move(ring)}});
    }
    if (held_.kind == Grip::Kind::None) return;
    if (changed_) {
        std::vector<std::pair<ObjectRef, Geometry>> shapes;
        for (auto& [ref, g] : working_) shapes.emplace_back(ref, clean(g));
        editor_->reshape(shapes);
        working_.clear();
        panel_->setLifted({});
    } else if (askFirst_ && (cursor_.x != from_.x || cursor_.y != from_.y)) {
        dropClick_ = true;
        std::vector<ObjectRef> objects;
        for (const auto& [ref, g] : original_) objects.push_back(ref);
        // outside the mouse event, as it opens a dialog
        QTimer::singleShot(0, this, [this, objects] {
            if (editor_->makeEditable(objects)) emit hint(tr("The copy can be edited now"));
        });
    }
    original_.clear();
    changed_ = askFirst_ = false;
    held_ = {};
    update();
}

void Tools::click(Point at, Qt::KeyboardModifiers modifiers) {
    if (std::exchange(dropClick_, false)) return;
    if (tool_ == Tool::Measure) return measured_.reset(), update();
    if (tool_ == Tool::Point) return create({Geometry::Type::Point, {{at}}});
    if (byClicks()) {
        cursor_ = at;
        if (tool_ == Tool::Polygon && path_.size() >= 3 && std::hypot(path_[0].x - at.x, path_[0].y - at.y) < toImage(8)) return finish();
        auto path = path_;
        path.push_back(at);
        return setPath(std::move(path));
    }
    if (tool_ != Tool::Select && tool_ != Tool::Shape) return;
    if (!(modifiers & Qt::ShiftModifier)) {
        const Grip grip = gripAt(at);
        if ((modifiers & Qt::AltModifier) && grip.kind == Grip::Kind::Vertex) return removeVertex(grip);
        if (grip.kind == Grip::Kind::Edge && !(modifiers & Qt::AltModifier)) {
            for (const auto& s : editor_->selection()) {
                if (s.ref != grip.object) continue;
                Geometry g = s.info.geometry;
                auto& ring = g.parts[grip.part];
                ring.insert(ring.begin() + ptrdiff_t(grip.at) + 1, nearestOnSegment(at, ring[grip.at], ring[grip.at + 1]));
                const std::vector<std::pair<ObjectRef, Geometry>> shapes{{s.ref, std::move(g)}};
                editor_->reshape(shapes);
                return;
            }
        }
        if (grip.kind == Grip::Kind::Vertex) return;
    }
    editor_->select(panel_->pick(at, toImage(4), filled_), modifiers & Qt::ShiftModifier);
}

bool Tools::doubleClick(Point) {
    if (!byClicks() || path_.empty()) return false;
    finish();
    return true;
}

void Tools::hover(Point at, Qt::KeyboardModifiers) {
    cursor_ = at;
    if (byClicks() && !path_.empty()) return canvas_->updateOverlay();
    if (tool_ != Tool::Shape || editor_->selection().empty()) return;
    if (const Grip g = gripAt(at); g != hover_) hover_ = g, canvas_->updateOverlay();
}

QCursor Tools::cursor() const {
    if (tool_ == Tool::Select) return Qt::ArrowCursor;
    if (tool_ != Tool::Shape) return Qt::CrossCursor;
    switch (held_.kind != Grip::Kind::None ? held_.kind : hover_.kind) {
        case Grip::Kind::Vertex: return Qt::PointingHandCursor;
        case Grip::Kind::Edge: return Qt::CrossCursor;
        case Grip::Kind::Inside: return Qt::SizeAllCursor;
        default: return Qt::ArrowCursor;
    }
}

void Tools::paint(QPainter& p, const View& view, double ratio) {
    const double w = view.width / ratio, h = view.height / ratio;
    const Projection to{view.x, view.y, view.scale / ratio, QRectF(-8, -8, w + 16, h + 16)};
    const auto stroke = [&](const QPainterPath& path) {  // black under white shows on any colour
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 0, 0, 200), 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
        p.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
    };

    QPainterPath outlines;
    std::vector<QPointF> handles;
    std::optional<QPointF> hovered;
    const bool shape = tool_ == Tool::Shape && editor_->selection().size() <= kMostObjects;
    for (const auto& s : editor_->selection()) {
        const auto it = working_.find(s.ref);
        const Geometry& g = it == working_.end() ? s.info.geometry : it->second;
        if (!overlaps(g.bounds(), view)) continue;
        if (g.type == Geometry::Type::Point) {
            const double r = pointDiameter(view.scale) / 2. / ratio + 3.5;
            outlines.addEllipse(to(g.parts[0][0]), r, r);
            continue;
        }
        for (size_t k = 0; k < g.parts.size(); ++k) {
            to.add(outlines, g.parts[k]);
            if (!shape || handles.size() > kMostHandles) continue;
            for (size_t i = 0; i < movable(g, k) && handles.size() <= kMostHandles; ++i)
                if (const QPointF q = to(g.parts[k][i]); to.shown.contains(q)) {
                    handles.push_back(q);
                    if (working_.empty() && hover_ == Grip{Grip::Kind::Vertex, s.ref, k, i}) hovered = q;
                }
        }
    }
    stroke(outlines);
    if (handles.size() <= kMostHandles) {
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::white);
        for (const auto& q : handles) p.drawRect(QRectF(q.x() - 3, q.y() - 3, 6, 6));
    }
    if (hovered) {
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(QColor("#ffb000"));
        p.drawRect(QRectF(hovered->x() - 4.5, hovered->y() - 4.5, 9, 9));
    }

    if (measured_) paintMeasure(p, view, ratio);
    if (path_.empty()) return;
    QPainterPath drawn;
    auto line = path_;
    if (byClicks()) line.push_back(cursor_);
    to.add(drawn, line);
    stroke(drawn);
    if (!byClicks()) return;
    p.setPen(QPen(Qt::black, 1));
    for (size_t i = 0; i < path_.size(); ++i) {
        const QPointF q = to(path_[i]);
        if (!to.shown.contains(q)) continue;
        const bool closes = tool_ == Tool::Polygon && i == 0 && path_.size() >= 3 && std::hypot(path_[0].x - cursor_.x, path_[0].y - cursor_.y) < toImage(8);
        p.setBrush(closes ? QColor("#ffb000") : QColor(Qt::white));
        const double r = closes ? 5 : 3;
        p.drawRect(QRectF(q.x() - r, q.y() - r, 2 * r, 2 * r));
    }
}

QString lengthText(double pixels, std::optional<double> micronsPerPixel) {
    const QLocale locale;
    if (!micronsPerPixel) return QObject::tr("%1 px").arg(locale.toString(pixels, 'f', pixels < 10 ? 1 : 0));
    const double um = pixels * *micronsPerPixel;
    return um >= 1000 ? QObject::tr("%1 mm").arg(locale.toString(um / 1000, 'f', um < 10000 ? 3 : 2)) : QObject::tr("%1 µm").arg(locale.toString(um, 'f', um < 100 ? 1 : 0));
}

void Tools::paintMeasure(QPainter& p, const View& view, double ratio) const {
    const auto at = [&](Point q) { return QPointF((q.x - view.x) * view.scale / ratio, (q.y - view.y) * view.scale / ratio); };
    const QPointF a = at(measured_->first), b = at(measured_->second);
    const double length = std::hypot(b.x() - a.x(), b.y() - a.y());
    const QPointF across = length > 0 ? QPointF(-(b.y() - a.y()), b.x() - a.x()) / length * 6 : QPointF();
    for (const auto& pen : {QPen(QColor(0, 0, 0, 200), 4), QPen(QColor("#ffb000"), 1.8)}) {
        p.setPen(pen);
        for (const auto& [from, to] : {std::pair{a, b}, {a - across, a + across}, {b - across, b + across}}) p.drawLine(from, to);
    }
    const auto* image = canvas_->image();
    const QString text = lengthText(std::hypot(measured_->second.x - measured_->first.x, measured_->second.y - measured_->first.y), image ? image->micronsPerPixel() : std::nullopt);
    QRectF box = p.fontMetrics().boundingRect(text).adjusted(-7, -4, 7, 4);
    box.moveCenter(b + QPointF(b.x() < a.x() ? -box.width() / 2 - 8 : box.width() / 2 + 8, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 200));
    p.drawRoundedRect(box, 4, 4);
    p.setPen(Qt::white);
    p.drawText(box, Qt::AlignCenter, text);
}

}  // namespace cs
