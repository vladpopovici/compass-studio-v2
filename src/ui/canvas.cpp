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

#include "render/gpu_renderer.h"

namespace cs {
namespace {

constexpr size_t kTileMemory = size_t(768) << 20;
constexpr double kMaxScale = 32;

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
        if (image_.width() != view.width || image_.height() != view.height)
            image_ = QImage(view.width, view.height, QImage::Format_RGB32);
        TilePlan plan;
        if (canvas_->tiles_) plan = planTiles(*canvas_->tiles_, view);
        auto& f = canvas_->frame_;
        f.draw = drawOnCpu(plan, canvas_->scene_, view, reinterpret_cast<uint32_t*>(image_.bits()));
        image_.setDevicePixelRatio(devicePixelRatioF());
        QPainter(this).drawImage(0, 0, image_);
        f.sharpness = plan.sharpness();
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
        const bool more = gpu_->draw(plan, canvas_->scene_, view, &f.draw);
        if (canvas_->measuring_) context()->functions()->glFinish();
        f.sharpness = plan.sharpness();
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

Canvas::Canvas(Renderer renderer, QWidget* parent) : QWidget(parent), renderer_(renderer) {
    setMouseTracking(true);
    setMinimumSize(320, 240);
    setCursor(Qt::OpenHandCursor);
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
    surface_->show();
}

void Canvas::setImage(std::shared_ptr<const ZarrPyramid> image) {
    scene_.groups.clear();
    // leave half the cores to drawing
    const int threads = std::clamp(int(std::thread::hardware_concurrency()) / 2, 2, 8);
    tiles_ = image ? std::make_unique<TileCache>(std::move(image), threads, kTileMemory) : nullptr;
    if (tiles_) connect(tiles_.get(), &TileCache::tileReady, this, &Canvas::refresh, Qt::QueuedConnection);
    fit();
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

void Canvas::refresh() { surface_->update(); }

void Canvas::drawNow() { surface_->repaint(); }

QImage Canvas::grabFrame() {
    if (auto* gl = qobject_cast<QOpenGLWidget*>(surface_)) return gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
    return surface_->grab().toImage().convertToFormat(QImage::Format_RGB32);
}

void Canvas::resizeEvent(QResizeEvent*) {
    surface_->setGeometry(rect());
    if (fitted_) fit();
}

void Canvas::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    dragFrom_ = e->position();
    setCursor(Qt::ClosedHandCursor);
}

void Canvas::mouseMoveEvent(QMouseEvent* e) {
    if (!tiles_) return;
    const double ratio = devicePixelRatioF();
    if (e->buttons() & Qt::LeftButton) {
        const QPointF d = e->position() - dragFrom_;
        dragFrom_ = e->position();
        setView(cx_ - d.x() * ratio / scale_, cy_ - d.y() * ratio / scale_, std::log2(scale_));
    }
    const View v = view();
    emit cursorMoved(v.x + e->position().x() * ratio / v.scale, v.y + e->position().y() * ratio / v.scale);
}

void Canvas::mouseReleaseEvent(QMouseEvent*) { setCursor(Qt::OpenHandCursor); }

void Canvas::wheelEvent(QWheelEvent* e) {
    zoomBy(e->angleDelta().y() / 120.0 / 3, e->position());  // three notches per pyramid level
    e->accept();
}

}  // namespace cs
