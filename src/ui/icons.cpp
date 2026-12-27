#include "ui/icons.h"

#include <QApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>

namespace cs {
namespace {

/// Draws on a grid of 24 × 24.
class Engine : public QIconEngine {
public:
    explicit Engine(Icon which) : which_(which) {}
    QIconEngine* clone() const override { return new Engine(which_); }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap out(size);
        out.fill(Qt::transparent);
        QPainter p(&out);
        paint(&p, QRect(QPoint(), size), mode, state);
        return out;
    }
    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State) override {
        const QPalette palette = QApplication::palette();
        const QColor color = palette.color(mode == QIcon::Disabled ? QPalette::Disabled : QPalette::Active, QPalette::ButtonText);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const double side = std::min(rect.width(), rect.height());
        p->translate(rect.center().x() + 0.5 - side / 2, rect.center().y() + 0.5 - side / 2);
        p->scale(side / 24, side / 24);
        p->setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath path;
        const auto polygon = [&](std::initializer_list<QPointF> points) {
            path.addPolygon(QPolygonF(QList<QPointF>(points)));
            path.closeSubpath();
        };
        const auto dots = [&](std::initializer_list<QPointF> points) {
            p->setBrush(color);
            for (const auto& q : points) p->drawRect(QRectF(q.x() - 1.6, q.y() - 1.6, 3.2, 3.2));
            p->setBrush(Qt::NoBrush);
        };
        switch (which_) {
            case Icon::Select: polygon({{6, 3}, {6, 18.5}, {10.2, 14.8}, {13, 20.5}, {15.4, 19.4}, {12.7, 13.8}, {18, 13.4}}); break;
            case Icon::Shape:
                polygon({{4, 6}, {19, 4}, {20, 17}, {8, 20}});
                dots({{4, 6}, {19, 4}, {20, 17}, {8, 20}});
                break;
            case Icon::Polygon: polygon({{12, 3}, {21, 9.5}, {17.5, 20}, {6.5, 20}, {3, 9.5}}); break;
            case Icon::Freehand:
                path.moveTo(7, 19);
                path.cubicTo(0, 14, 4, 4, 11, 5), path.cubicTo(15, 5.5, 14, 9, 18, 8.5), path.cubicTo(24, 9, 21, 19, 14, 17.5), path.cubicTo(11, 17, 10, 20.5, 7, 19);
                break;
            case Icon::Rectangle: path.addRect(3.5, 6, 17, 12); break;
            case Icon::Ellipse: path.addEllipse(QRectF(3, 6, 18, 12)); break;
            case Icon::Line:
                path.moveTo(3.5, 17), path.lineTo(9.5, 7), path.lineTo(14.5, 15), path.lineTo(20.5, 6);
                dots({{3.5, 17}, {9.5, 7}, {14.5, 15}, {20.5, 6}});
                break;
            case Icon::Point:
                p->setBrush(color);
                p->drawEllipse(QPointF(12, 12), 3, 3);
                p->setBrush(Qt::NoBrush);
                path.addEllipse(QPointF(12, 12), 8, 8);
                break;
            case Icon::Measure:
                polygon({{2.5, 16.5}, {16.5, 2.5}, {21.5, 7.5}, {7.5, 21.5}});
                for (const double t : {3.5, 7., 10.5}) path.moveTo(2.5 + t, 16.5 - t), path.lineTo(5 + t, 19 - t);
                break;
            case Icon::Undo:
            case Icon::Redo:
                if (which_ == Icon::Redo) p->translate(24, 0), p->scale(-1, 1);
                path.moveTo(8, 4.5), path.lineTo(3.5, 9), path.lineTo(8, 13.5);
                path.moveTo(3.5, 9), path.lineTo(14.5, 9), path.arcTo(QRectF(9, 9, 11, 10), 90, -180), path.lineTo(10, 19);
                break;
            case Icon::Delete:
                path.moveTo(4, 6.5), path.lineTo(20, 6.5);
                path.moveTo(9, 6.5), path.lineTo(9.5, 3.5), path.lineTo(14.5, 3.5), path.lineTo(15, 6.5);
                path.moveTo(6, 6.5), path.lineTo(7, 20.5), path.lineTo(17, 20.5), path.lineTo(18, 6.5);
                path.moveTo(10, 10.5), path.lineTo(10, 16.5), path.moveTo(14, 10.5), path.lineTo(14, 16.5);
                break;
            case Icon::Add: path.moveTo(12, 5), path.lineTo(12, 19), path.moveTo(5, 12), path.lineTo(19, 12); break;
            case Icon::Close: path.moveTo(7, 7), path.lineTo(17, 17), path.moveTo(17, 7), path.lineTo(7, 17); break;
        }
        p->drawPath(path);
        p->restore();
    }

private:
    Icon which_;
};

}  // namespace

QIcon icon(Icon which) { return QIcon(new Engine(which)); }

QIcon swatch(const QColor& color) {
    QPixmap p(24, 24);
    p.fill(Qt::transparent);
    QPainter painter(&p);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(4, 4, 16, 16), 4, 4);
    return p;
}

}  // namespace cs
