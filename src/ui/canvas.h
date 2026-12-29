#pragma once
#include <QCursor>
#include <QPointF>
#include <QWidget>
#include <functional>
#include <memory>

#include "annot/geometry.h"
#include "core/view.h"
#include "image/tile_cache.h"
#include "render/cpu_renderer.h"
#include "render/scene.h"

class QPainter;

namespace cs {

/// What the mouse does on the slide besides moving it. Points are in level-0 px.
class Interactor {
public:
    virtual ~Interactor() = default;
    /// The left button went down; true to receive the drag, false to let it pan.
    virtual bool press(Point at, Qt::KeyboardModifiers modifiers) = 0;
    virtual void drag(Point at) = 0;
    virtual void release() = 0;  // the end of a drag received
    virtual void click(Point at, Qt::KeyboardModifiers modifiers) = 0;  // pressed and released in place
    virtual bool doubleClick(Point at) = 0;
    virtual void hover(Point at, Qt::KeyboardModifiers modifiers) = 0;
    virtual QCursor cursor() const = 0;
    virtual void paint(QPainter& painter, const View& view, double pixelRatio) = 0;  // over the slide
};

/// The slide: pans by dragging, zooms with the wheel around the cursor. Draws on the
/// CPU or the GPU; the picture and the interaction are the same.
class Canvas : public QWidget {
    Q_OBJECT
public:
    enum class Renderer { Cpu, Gpu };

    explicit Canvas(Renderer renderer, QWidget* parent = nullptr);
    ~Canvas() override;

    void setRenderer(Renderer renderer);
    Renderer renderer() const { return renderer_; }

    void setImage(std::shared_ptr<const ZarrPyramid> image);
    const ZarrPyramid* image() const { return tiles_ ? &tiles_->image() : nullptr; }
    void setGroups(std::vector<GroupLayer> groups);
    void setSceneStyle(const SceneStyle& style);
    struct Mask {
        std::shared_ptr<const ZarrPyramid> labels;
        std::shared_ptr<const MaskColors> colors;
    };
    /// The masks to show, the last on top. Tiles of those shown before stay in memory.
    void setMasks(const std::vector<Mask>& masks);

    /// Centre of the view in level-0 px and zoom (log2 of screen px per level-0 px).
    void setView(double centreX, double centreY, double zoom);
    void fit();
    void zoomBy(double steps, QPointF anchor);
    View view() const;

    struct Frame {
        DrawStats draw;
        double sharpness = 1;
        double totalMs = 0;  // the paint event, including the wait for the GPU while measuring
        bool complete = false;
        long number = 0;  // counts the frames drawn
    };
    /// Without one, dragging pans. Not owned.
    void setInteractor(Interactor* interactor);
    /// Shows or hides what the interactor paints; it costs a little on every frame.
    void setOverlayVisible(bool on);
    void updateOverlay();
    void updateCursor();

    const Frame& lastFrame() const { return frame_; }
    TileCache* tiles() const { return tiles_.get(); }
    /// Waits for the GPU at the end of each frame, so that totalMs includes its work.
    void setMeasuring(bool on) { measuring_ = on; }
    /// Draws and shows a frame now, on the GPU with the next events.
    void drawNow();
    QImage grabFrame();

signals:
    void viewChanged();
    void resized();
    void drawnCompletely(Renderer by);  // nothing is missing in the frame just drawn
    void cursorMoved(double x, double y);  // level-0 px

protected:
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;

private:
    class CpuSurface;
    class GpuSurface;
    class Overlay;
    enum class Press { None, Pan, Tool, Swallowed };
    std::vector<MaskPlan> planMasks(const View& view) const;
    void refresh();
    Point toImage(QPointF position) const;

    Renderer renderer_;
    QWidget* surface_ = nullptr;
    std::unique_ptr<TileCache> tiles_;
    struct MaskTiles {
        Mask mask;
        std::unique_ptr<TileCache> tiles;
    };
    std::vector<MaskTiles> masks_;
    Scene scene_;
    double cx_ = 0, cy_ = 0, scale_ = 1;
    bool fitted_ = true;
    Interactor* interactor_ = nullptr;
    QWidget* overlay_ = nullptr;
    bool stale_ = true;  // the picture of the CPU surface
    Press press_ = Press::None;
    bool moved_ = false;
    QPointF pressedAt_, dragFrom_;
    Frame frame_;
    bool measuring_ = false;
};

}  // namespace cs
