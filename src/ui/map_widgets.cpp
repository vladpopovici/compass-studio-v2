#include "ui/map_widgets.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

#include "ui/tools.h"

namespace cs {
namespace {

constexpr int kMapSize = 190, kMargin = 12;
constexpr int kMostTiles = 64;  // of the coarsest level

/// The coarsest level, made to fit the map.
QImage thumbnail(const ZarrPyramid& image, int width, int height) {
    const int level = image.levels() - 1;
    if (image.columns(level) * image.rows(level) > kMostTiles) return {};
    QImage all(image.levelWidth(level), image.levelHeight(level), QImage::Format_RGB32);
    all.fill(Qt::white);
    {
        QPainter p(&all);
        for (int row = 0; row < image.rows(level); ++row)
            for (int col = 0; col < image.columns(level); ++col) {
                const Tile t = image.readTile({level, col, row});
                if (t.width > 0)
                    p.drawImage(col * image.tileSize(), row * image.tileSize(), QImage(reinterpret_cast<const uchar*>(t.pixels.data()), t.width, t.height, t.width * 4, QImage::Format_RGB32));
            }
    }
    return all.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

}  // namespace

OverviewMap::OverviewMap(Canvas* canvas) : QWidget(canvas), canvas_(canvas) {
    setObjectName("overview");
    setCursor(Qt::PointingHandCursor);
    worker_.setMaxThreadCount(1);
    // Ten times a second is enough, and together with the slide: a repaint of its own
    // would cost the GPU a frame.
    later_.setSingleShot(true);
    connect(&later_, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    connect(canvas, &Canvas::viewChanged, this, [this] {
        later_.start(120);  // the last place, once the slide rests
        if (!last_.isValid() || last_.elapsed() >= 100) last_.start(), update();
    });
    resize(0, 0);
}

OverviewMap::~OverviewMap() { worker_.waitForDone(); }

void OverviewMap::setImage(std::shared_ptr<const ZarrPyramid> image) {
    picture_ = {};
    imageWidth_ = image->width(), imageHeight_ = image->height();
    const double f = double(kMapSize) / std::max(imageWidth_, imageHeight_);
    resize(std::max(8, int(std::lround(imageWidth_ * f))) + 2, std::max(8, int(std::lround(imageHeight_ * f))) + 2);
    place();
    update();
    const double ratio = devicePixelRatioF();
    worker_.start([this, image, ratio, n = ++loading_, w = int((width() - 2) * ratio), h = int((height() - 2) * ratio)] {
        QImage picture;
        try {
            picture = thumbnail(*image, w, h);
        } catch (const std::exception&) {
            return;  // the canvas reports what cannot be read
        }
        QMetaObject::invokeMethod(this, [this, picture, n] {
            if (n != loading_) return;
            picture_ = picture;
            update();
        }, Qt::QueuedConnection);
    });
}

void OverviewMap::place() { move(canvas_->width() - width() - kMargin, canvas_->height() - height() - kMargin); }

double OverviewMap::factor() const { return imageWidth_ ? double(width() - 2) / imageWidth_ : 1; }

void OverviewMap::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QRect inner = rect().adjusted(1, 1, -1, -1);
    p.fillRect(rect(), QColor(0, 0, 0, 190));
    if (picture_.isNull()) p.fillRect(inner, QColor(235, 235, 235));
    else p.drawImage(inner, picture_);
    const View v = canvas_->view();
    const double f = factor();
    QRectF shown(1 + v.x * f, 1 + v.y * f, v.width / v.scale * f, v.height / v.scale * f);
    shown = shown.intersected(QRectF(inner));
    if (shown.isEmpty()) return;
    // deep in the slide the frame would be a dot
    if (const double lack = 8 - shown.width(); lack > 0) shown.adjust(-lack / 2, 0, lack / 2, 0);
    if (const double lack = 8 - shown.height(); lack > 0) shown.adjust(0, -lack / 2, 0, lack / 2);
    p.setRenderHint(QPainter::Antialiasing);
    for (const auto& pen : {QPen(QColor(0, 0, 0, 180), 3.5), QPen(QColor("#ffb000"), 1.6)}) p.setPen(pen), p.drawRect(shown.adjusted(1, 1, -1, -1));
}

void OverviewMap::go(QPointF at) {
    const double f = factor();
    canvas_->setView(std::clamp((at.x() - 1) / f, 0., double(imageWidth_)), std::clamp((at.y() - 1) / f, 0., double(imageHeight_)), std::log2(canvas_->view().scale));
}

void OverviewMap::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && canvas_->image()) go(e->position());
}

void OverviewMap::mouseMoveEvent(QMouseEvent* e) {
    if (e->buttons() & Qt::LeftButton && canvas_->image()) go(e->position());
}

void OverviewMap::wheelEvent(QWheelEvent* e) {
    // around the middle: the cursor is not over the place it points to
    canvas_->zoomBy(e->angleDelta().y() / 120.0 / 3, QPointF(canvas_->width() / 2.0, canvas_->height() / 2.0));
    e->accept();
}

ScaleBar::ScaleBar(Canvas* canvas) : QWidget(canvas), canvas_(canvas) {
    setObjectName("scaleBar");
    setAttribute(Qt::WA_TransparentForMouseEvents);
    resize(176, 34);
    connect(canvas, &Canvas::viewChanged, this, [this] {
        if (const double scale = canvas_->view().scale; scale != scale_) scale_ = scale, update();
    });
}

void ScaleBar::place() { move(kMargin, canvas_->height() - height() - kMargin); }

double ScaleBar::roundLength(double most) {
    const double ten = std::pow(10, std::floor(std::log10(most)));
    for (const double k : {5., 2.})
        if (k * ten <= most) return k * ten;
    return ten;
}

void ScaleBar::paintEvent(QPaintEvent*) {
    const auto* image = canvas_->image();
    if (!image) return;
    const double perPx = image->micronsPerPixel().value_or(1), screen = canvas_->view().scale / devicePixelRatioF() / perPx;  // widget px per unit
    const double length = roundLength((width() - 16) / screen), wide = length * screen;
    const QLocale locale;
    const auto plain = [&](double v) { return locale.toString(v, 'g', 6); };
    const QString text = !image->micronsPerPixel() ? tr("%1 px").arg(plain(length)) : length >= 1000 ? tr("%1 mm").arg(plain(length / 1000)) : tr("%1 µm").arg(plain(length));
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 150));
    p.drawRoundedRect(QRectF(0, 0, wide + 16, height()), 4, 4);
    p.fillRect(QRectF(8, height() - 10, wide, 3), Qt::white);
    p.setPen(Qt::white);
    p.drawText(QRectF(0, 2, wide + 16, height() - 13), Qt::AlignCenter, text);
}

}  // namespace cs
