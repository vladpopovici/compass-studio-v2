#include "ui/theme.h"

#include <QApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QStyleOption>

namespace cs {
namespace {

class Style : public QProxyStyle {
public:
    Style() : QProxyStyle(QStyleFactory::create("Fusion")) {}

    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter, const QWidget* widget) const override {
        if (element == PE_IndicatorItemViewItemCheck || element == PE_IndicatorCheckBox)
            drawCheckBox(*option, *painter, element == PE_IndicatorItemViewItemCheck);
        else
            QProxyStyle::drawPrimitive(element, option, painter, widget);
    }

private:
    static void drawCheckBox(const QStyleOption& o, QPainter& p, bool inRow) {
        const bool enabled = o.state & State_Enabled, some = o.state & State_NoChange, on = (o.state & State_On) || some;
        const auto group = enabled ? QPalette::Active : QPalette::Disabled;
        const QColor fill = !on ? o.palette.color(group, QPalette::Base)
                            : enabled ? o.palette.color(group, QPalette::Accent) : o.palette.color(group, QPalette::Button);
        QColor edge = on && enabled ? fill : o.palette.color(QPalette::Active, QPalette::PlaceholderText);
        if (enabled && (o.state & State_MouseOver)) edge = o.palette.color(group, QPalette::Text);
        if (inRow && (o.state & State_Selected)) edge = o.palette.color(group, QPalette::HighlightedText);

        const double side = std::min(o.rect.width(), o.rect.height()) - 1;
        QRectF box(0, 0, side, side);
        box.moveCenter(QRectF(o.rect).center());
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(edge, 1.2));
        p.setBrush(fill);
        p.drawRoundedRect(box, 2.5, 2.5);
        const auto at = [&](double x, double y) { return QPointF(box.left() + x * side, box.top() + y * side); };
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(enabled ? QColor(Qt::white) : o.palette.color(group, QPalette::Text), side / 7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (some) {
            p.drawLine(at(.27, .5), at(.73, .5));
        } else if (on) {
            QPainterPath tick(at(.24, .53));
            tick.lineTo(at(.43, .71));
            tick.lineTo(at(.76, .31));
            p.drawPath(tick);
        }
        p.restore();
    }
};

}  // namespace

void applyTheme(QApplication& app) {
    app.setStyle(new Style);
    QPalette p;
    p.setColor(QPalette::Window, 0xff24272c), p.setColor(QPalette::Base, 0xff1f2226), p.setColor(QPalette::AlternateBase, 0xff24272c);
    p.setColor(QPalette::Button, 0xff2d3137);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText}) p.setColor(role, 0xffdfe3e8);
    p.setColor(QPalette::PlaceholderText, 0xff8b939e), p.setColor(QPalette::ToolTipBase, 0xff2d3137);
    p.setColor(QPalette::Link, 0xff6db3e2), p.setColor(QPalette::LinkVisited, 0xff6db3e2);
    p.setColor(QPalette::Highlight, 0xff3d7eae), p.setColor(QPalette::HighlightedText, 0xffffffff), p.setColor(QPalette::Accent, 0xff4f9bd0);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) p.setColor(QPalette::Disabled, role, 0xff6b727c);
    app.setPalette(p);
}

}  // namespace cs
