#include "ui/canvas.h"

#include <QImage>
#include <QMouseEvent>
#include <QOpenGLFunctions>
#include <QOpenGLWidget>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <thread>
#include <utility>

#include "render/gpu_renderer.h"

namespace cs {
namespace {

constexpr size_t kTileMemory = size_t(768) << 20;
constexpr size_t kMaskMemory = size_t(128) << 20;  // per mask
constexpr double kMaxScale = 32;

double sharpnessOf(const TilePlan& plan, const std::vector<MaskPlan>& masks) {
    double least = plan.sharpness();
    for (const auto& m : masks) least = std::min(least, m.tiles.sharpness());
    return least;
}

double msSince(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

}  // namespace

class Canvas::CpuSurface : public QWidget {
public:
    explicit CpuSurface(Canvas* c) : QWidget(c), canvas_(c) {
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto start = std::chrono::steady_clock::now();
        const View view = canvas_->view();
        // often only what lies on top of it has changed
        if (!canvas_->stale_ && image_.width() == view.width && image_.height() == view.height) {
            QPainter(this).drawImage(0, 0, image_);
            return;
        }
        canvas_->stale_ = false;
        if (image_.width() != view.width || image_.height() != view.height)
            image_ = QImage(view.width, view.height, QImage::Format_RGB32);
        TilePlan plan;
        if (canvas_->tiles_) plan = planTiles(*canvas_->tiles_, view);
        auto& f = canvas_->frame_;
        const auto masks = canvas_->planMasks(view);
        f.draw = drawOnCpu(plan, canvas_->scene_, view, reinterpret_cast<uint32_t*>(image_.bits()), masks);
        image_.setDevicePixelRatio(devicePixelRatioF());
        QPainter(this).drawImage(0, 0, image_);
        f.sharpness = sharpnessOf(plan, masks);
        f.complete = f.sharpness == 1;
        f.totalMs = msSince(start);
        ++f.number;
        if (f.complete) QMetaObject::invokeMethod(canvas_, [c = canvas_] { emit c->drawnCompletely(Renderer::Cpu); }, Qt::QueuedConnection);
    }

private:
    Canvas* canvas_;
    QImage image_;
};

class Canvas::GpuSurface : public QOpenGLWidget {
public:
    explicit GpuSurface(Canvas* c) : QOpenGLWidget(c), canvas_(c) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        QSurfaceFormat f;
        f.setVersion(3, 3);
        f.setProfile(QSurfaceFormat::CoreProfile);
        f.setStencilBufferSize(8);
        setFormat(f);
    }
    ~GpuSurface() override {
        makeCurrent();
        gpu_.reset();
        doneCurrent();
    }

protected:
    void initializeGL() override {
        gpu_ = std::make_unique<GpuRenderer>();
        gpu_->initialize();
    }
    void paintGL() override {
        const auto start = std::chrono::steady_clock::now();
        const View view = canvas_->view();
        TilePlan plan;
        if (canvas_->tiles_) plan = planTiles(*canvas_->tiles_, view);
        auto& f = canvas_->frame_;
        const auto masks = canvas_->planMasks(view);
        const bool more = gpu_->draw(plan, canvas_->scene_, view, &f.draw, masks);
        if (canvas_->measuring_) context()->functions()->glFinish();
        f.sharpness = sharpnessOf(plan, masks);
        f.complete = f.sharpness == 1 && !more;
        f.totalMs = msSince(start);
        ++f.number;
        if (f.complete) QMetaObject::invokeMethod(canvas_, [c = canvas_] { emit c->drawnCompletely(Renderer::Gpu); }, Qt::QueuedConnection);
        if (more) QMetaObject::invokeMethod(this, qOverload<>(&QWidget::update), Qt::QueuedConnection);
    }

private:
    Canvas* canvas_;
    std::unique_ptr<GpuRenderer> gpu_;
};

class Canvas::Overlay : public QWidget {
public:
    explicit Overlay(Canvas* c) : QWidget(c), canvas_(c) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (!canvas_->interactor_ || !canvas_->tiles_) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        canvas_->interactor_->paint(p, canvas_->view(), devicePixelRatioF());
    }

private:
    Canvas* canvas_;
};

Canvas::Canvas(Renderer renderer, QWidget* parent) : QWidget(parent), renderer_(renderer) {
    setMouseTracking(true);
    setMinimumSize(320, 240);
    setFocusPolicy(Qt::ClickFocus);
    setCursor(Qt::OpenHandCursor);
    overlay_ = new Overlay(this);
    setRenderer(renderer);
}

Canvas::~Canvas() {
    delete surface_;  // before the scene and the tiles it draws
}

void Canvas::setRenderer(Renderer renderer) {
    delete surface_;
    renderer_ = renderer;
    surface_ = renderer == Renderer::Gpu ? static_cast<QWidget*>(new GpuSurface(this)) : new CpuSurface(this);
    surface_->setGeometry(rect());
    surface_->lower();  // under the overlay
    surface_->show();
    stale_ = true;
}

void Canvas::setImage(std::shared_ptr<const ZarrPyramid> image) {
    scene_.groups.clear();
    masks_.clear();
    // leave half the cores to drawing
    const int threads = std::clamp(int(std::thread::hardware_concurrency()) / 2, 2, 8);
    tiles_ = image ? std::make_unique<TileCache>(std::move(image), threads, kTileMemory) : nullptr;
    if (tiles_) connect(tiles_.get(), &TileCache::tileReady, this, &Canvas::refresh, Qt::QueuedConnection);
    fit();
}

void Canvas::setMasks(const std::vector<Mask>& masks) {
    std::vector<MaskTiles> now;
    for (const auto& m : masks) {
        const auto had = std::find_if(masks_.begin(), masks_.end(), [&](const auto& t) { return t.mask.labels == m.labels; });
        MaskTiles t{m, had == masks_.end() ? nullptr : std::move(had->tiles)};
        if (!t.tiles) {
            t.tiles = std::make_unique<TileCache>(m.labels, 2, kMaskMemory);
            connect(t.tiles.get(), &TileCache::tileReady, this, &Canvas::refresh, Qt::QueuedConnection);
        }
        now.push_back(std::move(t));
    }
    masks_ = std::move(now);
    refresh();
}

std::vector<MaskPlan> Canvas::planMasks(const View& view) const {
    std::vector<MaskPlan> out;
    for (const auto& m : masks_) out.push_back({planTiles(*m.tiles, view), m.mask.colors});
    return out;
}

void Canvas::setGroups(std::vector<GroupLayer> groups) {
    scene_.groups = std::move(groups);
    refresh();
}

void Canvas::setSceneStyle(const SceneStyle& style) {
    scene_.style = style;
    refresh();
}

View Canvas::view() const {
    const double ratio = devicePixelRatioF();
    View v;
    v.width = std::max(1, int(std::lround(width() * ratio))), v.height = std::max(1, int(std::lround(height() * ratio)));
    v.scale = scale_;
    v.x = cx_ - v.width / scale_ / 2, v.y = cy_ - v.height / scale_ / 2;
    return v;
}

void Canvas::setView(double x, double y, double zoom) {
    cx_ = x, cy_ = y, scale_ = std::exp2(zoom);
    fitted_ = false;
    refresh();
    emit viewChanged();
}

void Canvas::fit() {
    if (!tiles_) return refresh();
    const View v = view();
    const auto& image = tiles_->image();
    scale_ = std::min(double(v.width) / image.width(), double(v.height) / image.height());
    cx_ = image.width() / 2.0, cy_ = image.height() / 2.0;
    fitted_ = true;
    refresh();
    emit viewChanged();
}

void Canvas::zoomBy(double steps, QPointF anchor) {
    if (!tiles_) return;
    const View v = view();
    const double ratio = devicePixelRatioF(), px = anchor.x() * ratio, py = anchor.y() * ratio;
    const double x = v.x + px / v.scale, y = v.y + py / v.scale;
    const double least = std::min(double(v.width) / image()->width(), double(v.height) / image()->height()) / 2;
    scale_ = std::clamp(scale_ * std::exp2(steps), least, kMaxScale);
    cx_ = x + (v.width / 2.0 - px) / scale_, cy_ = y + (v.height / 2.0 - py) / scale_;
    fitted_ = false;
    refresh();
    emit viewChanged();
}

void Canvas::refresh() {
    stale_ = true;
    surface_->update();
    updateOverlay();
}

void Canvas::drawNow() {
    stale_ = true;
    // OpenGL: with what else is to be drawn in the window, as in normal use
    if (renderer_ == Renderer::Gpu) surface_->update();
    else surface_->repaint();
}

void Canvas::setInteractor(Interactor* interactor) {
    interactor_ = interactor;
    updateCursor();
}

void Canvas::setOverlayVisible(bool on) { overlay_->setVisible(on); }

void Canvas::updateOverlay() {
    if (overlay_->isVisible()) overlay_->update();
}

void Canvas::updateCursor() {
    setCursor(press_ == Press::Pan && moved_ ? QCursor(Qt::ClosedHandCursor) : interactor_ ? interactor_->cursor() : QCursor(Qt::OpenHandCursor));
}

Point Canvas::toImage(QPointF position) const {
    const View v = view();
    const double ratio = devicePixelRatioF();
    return {v.x + position.x() * ratio / v.scale, v.y + position.y() * ratio / v.scale};
}

QImage Canvas::grabFrame() {
    if (auto* gl = qobject_cast<QOpenGLWidget*>(surface_)) return gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
    return surface_->grab().toImage().convertToFormat(QImage::Format_RGB32);
}

void Canvas::resizeEvent(QResizeEvent*) {
    surface_->setGeometry(rect());
    overlay_->setGeometry(rect());
    stale_ = true;
    if (fitted_) fit();
    emit resized();
}

void Canvas::mousePressEvent(QMouseEvent* e) {
    if (!tiles_ || (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton)) return;
    if (press_ != Press::None && e->buttons() != e->button()) return;  // a second button (a lone one: the release was lost)
    pressedAt_ = dragFrom_ = e->position();
    moved_ = false;
    const bool taken = e->button() == Qt::LeftButton && interactor_ && interactor_->press(toImage(e->position()), e->modifiers());
    press_ = taken ? Press::Tool : Press::Pan;
    if (e->button() == Qt::MiddleButton) moved_ = true;  // never a click
    updateCursor();
}

void Canvas::mouseMoveEvent(QMouseEvent* e) {
    if (!tiles_) return;
    // a hand is not perfectly still while it clicks
    if (press_ != Press::None && !moved_ && (e->position() - pressedAt_).manhattanLength() > 3) moved_ = true, updateCursor();
    const Point at = toImage(e->position());
    if (press_ == Press::Pan && moved_) {
        const double ratio = devicePixelRatioF();
        const QPointF d = e->position() - dragFrom_;
        dragFrom_ = e->position();
        setView(cx_ - d.x() * ratio / scale_, cy_ - d.y() * ratio / scale_, std::log2(scale_));
    } else if (press_ == Press::Tool && moved_) {
        interactor_->drag(at);
    } else if (press_ == Press::None && interactor_) {
        interactor_->hover(at, e->modifiers());
        updateCursor();
    }
    emit cursorMoved(at.x, at.y);
}

void Canvas::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton) return;
    // first, because what follows can open a dialog
    const Press was = std::exchange(press_, Press::None);
    const bool moved = std::exchange(moved_, false);
    if (interactor_ && was == Press::Tool) interactor_->release();
    if (interactor_ && !moved && (was == Press::Tool || was == Press::Pan)) interactor_->click(toImage(pressedAt_), e->modifiers());
    updateCursor();
}

void Canvas::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && tiles_ && interactor_ && interactor_->doubleClick(toImage(e->position()))) press_ = Press::Swallowed;
    else mousePressEvent(e);
}

void Canvas::wheelEvent(QWheelEvent* e) {
    zoomBy(e->angleDelta().y() / 120.0 / 3, e->position());  // three notches per pyramid level
    e->accept();
}

}  // namespace cs
