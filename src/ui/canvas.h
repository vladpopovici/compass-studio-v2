#pragma once
#include <QPointF>
#include <QWidget>
#include <functional>
#include <memory>

#include "core/view.h"
#include "image/tile_cache.h"
#include "render/cpu_renderer.h"
#include "render/scene.h"

namespace cs {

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
    const Frame& lastFrame() const { return frame_; }
    TileCache* tiles() const { return tiles_.get(); }
    /// Waits for the GPU at the end of each frame, so that totalMs includes its work.
    void setMeasuring(bool on) { measuring_ = on; }
    /// Draws and shows a frame now.
    void drawNow();
    QImage grabFrame();

signals:
    void viewChanged();
    void drawnCompletely(Renderer by);  // nothing is missing in the frame just drawn
    void cursorMoved(double x, double y);  // level-0 px

protected:
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;

private:
    class CpuSurface;
    class GpuSurface;
    void refresh();

    Renderer renderer_;
    QWidget* surface_ = nullptr;
    std::unique_ptr<TileCache> tiles_;
    Scene scene_;
    double cx_ = 0, cy_ = 0, scale_ = 1;
    bool fitted_ = true;
    QPointF dragFrom_;
    Frame frame_;
    bool measuring_ = false;
};

}  // namespace cs
