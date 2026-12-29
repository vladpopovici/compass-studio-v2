#include "app/bench.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace cs {
namespace {

double round1(double v) { return std::round(v * 10) / 10; }

QJsonObject summary(std::vector<double> v) {
    if (v.empty()) return {};
    std::sort(v.begin(), v.end());
    const auto at = [&](double p) { return round1(v[std::min(v.size() - 1, size_t(p * double(v.size())))]); };
    return {{"n", int(v.size())}, {"p50", at(.5)}, {"p95", at(.95)}, {"max", round1(v.back())}};
}

class Bench {
public:
    Bench(Canvas* canvas, AnnotationPanel* panel, QString shots) : canvas_(canvas), panel_(panel), shots_(std::move(shots)) {
        canvas_->setMeasuring(true);
    }

    /// Draws at most every 13 ms (75 Hz) until nothing is missing. Loading time counts.
    QJsonObject settle(const char* name, bool shot = true) {
        QElapsedTimer total;
        total.start();
        std::vector<double> frames;
        do frames.push_back(frame());
        while ((!canvas_->lastFrame().complete || panel_->busy()) && total.elapsed() < 60000);
        const double ms = round1(double(total.nsecsElapsed()) / 1e6);
        // the frame that follows the last arrival
        frames.push_back(frame());
        const auto& f = canvas_->lastFrame();
        if (shot && !shots_.isEmpty()) canvas_->grabFrame().save(QString("%1/%2.png").arg(shots_, name));
        return {{"step", name}, {"complete_ms", ms}, {"longest_frame_ms", round1(*std::max_element(frames.begin(), frames.end()))},
                {"shapes", qint64(f.draw.shapes)}, {"marks", qint64(f.draw.marks)}};
    }

    /// Pans at `speed` screen px per second for `seconds`, back and forth over `reach` screen px.
    QJsonObject pan(const char* name, double x, double y, double zoom, double speed, double seconds, double reach) {
        canvas_->setView(x, y, zoom);
        settle(name, false);
        canvas_->tiles()->takeLatencies();
        std::vector<double> work, interval, image, annotations;
        double sharp = 0;
        QElapsedTimer clock;
        clock.start();
        double last = 0;
        for (double t = 0; t < seconds; t = double(clock.nsecsElapsed()) / 1e9) {
            const double way = std::fmod(t * speed, 2 * reach);
            const double along = std::min(way, 2 * reach - way) / std::exp2(zoom);
            canvas_->setView(x + along, y + along / 3, zoom);
            work.push_back(frame());
            const double now = double(clock.nsecsElapsed()) / 1e6;
            interval.push_back(now - last);
            last = now;
            const auto& f = canvas_->lastFrame();
            sharp += f.sharpness;
            image.push_back(f.draw.imageMs), annotations.push_back(f.draw.annotationMs);
        }
        return {{"pan", name}, {"interval_ms", summary(interval)}, {"frame_ms", summary(work)}, {"image_ms", summary(image)},
                {"annotation_ms", summary(annotations)}, {"sharp", std::round(sharp / double(work.size()) * 1000) / 1000},
                {"tile_latency_ms", summary(canvas_->tiles()->takeLatencies())}};
    }

    /// Milliseconds to draw one frame, on the GPU including its work; then waits for
    /// the next 75 Hz tick. Qt may draw an OpenGL frame only once events are handled.
    double frame() {
        QElapsedTimer t;
        t.start();
        const long before = canvas_->lastFrame().number;
        canvas_->drawNow();
        double ms = double(t.nsecsElapsed()) / 1e6;
        while (canvas_->lastFrame().number == before && t.elapsed() < 1000) QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        ms = std::max(ms, canvas_->lastFrame().totalMs);
        do QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        while (double(t.nsecsElapsed()) / 1e6 < 13.3 && (QThread::usleep(200), true));
        return ms;
    }

private:
    Canvas* canvas_;
    AnnotationPanel* panel_;
    QString shots_;
};

}  // namespace

int runBench(MainWindow& window, const QString& shots) {
    Canvas* canvas = window.canvas();
    AnnotationPanel* panel = window.panel();
    canvas->setFixedSize(1400, 900);
    window.adjustSize();
    for (int i = 0; i < 20; ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    Bench bench(canvas, panel, shots);
    const auto print = [](const QJsonObject& o) {
        std::puts(QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
        std::fflush(stdout);
    };
    canvas->fit();
    print(bench.settle("image-fit"));

    // the densest cell of the annotations, found once they are loaded
    std::vector<GroupLayer> groups;
    QObject::connect(panel, &AnnotationPanel::groupsChanged, panel, [&](const std::vector<GroupLayer>& g) { groups = g; });
    panel->showAll(true);
    print(bench.settle("annotations-loaded-fit"));
    std::map<std::pair<int, int>, uint32_t> count;
    for (const auto& g : groups)
        for (const auto& c : g.polygons->chunks) count[{c.col, c.row}] += c.count;
    if (count.empty()) return 1;
    const auto dense = std::max_element(count.begin(), count.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
    const double x = (dense.first + .5) * PolygonSet::kCell, y = (dense.second + .5) * PolygonSet::kCell;
    size_t bytes = 0, polygons = 0;
    for (const auto& g : groups) bytes += g.polygons->bytes(), polygons += g.polygons->size();
    print(QJsonObject{{"polygons", qint64(polygons)}, {"annotation_mb", qint64(bytes >> 20)}});

    const std::pair<const char*, double> steps[] = {{"zoom-6", -6}, {"zoom-5", -5}, {"zoom-3.5", -3.5}, {"zoom-2.5", -2.5}, {"zoom-1.5", -1.5}, {"zoom0", 0}, {"zoom2", 2}};
    for (const auto& [name, zoom] : steps) {
        canvas->setView(x, y, zoom);
        print(bench.settle(name));
        if (!shots.isEmpty() && zoom == -1.5) window.grab().save(shots + "/window.png");
    }
    // far out a longer way would leave the tissue
    print(bench.pan("pan-6", x, y, -6, 1500, 3, 150));
    print(bench.pan("pan-5", x, y, -5, 1500, 3, 300));
    print(bench.pan("pan-3.5", x, y, -3.5, 1500, 3, 800));
    print(bench.pan("pan-2.5", x, y, -2.5, 1500, 3, 2250));
    print(bench.pan("pan-1.5", x, y, -1.5, 1500, 3, 2250));
    print(bench.pan("pan0", x, y, 0, 1500, 3, 2250));
    print(bench.pan("fling0", x, y, 0, 6000, 2, 12000));
    SceneStyle faint;
    faint.imageOpacity = faint.annotationOpacity = 0.5f;
    canvas->setSceneStyle(faint);
    canvas->setView(x, y, -1.5);
    print(bench.settle("faint"));
    print(bench.pan("faint-pan-2.5", x, y, -2.5, 1500, 2, 2250));
    print(bench.pan("faint-pan-1.5", x, y, -1.5, 1500, 2, 2250));
    faint.fill = false;
    canvas->setSceneStyle(faint);
    canvas->setView(x, y, -1.5);
    print(bench.settle("faint-outlines"));
    canvas->setSceneStyle(window.display()->sceneStyle());
    if (!window.masks()->masks().empty()) {
        window.masks()->showAll(true);
        canvas->fit();
        print(bench.settle("masks-fit"));
        for (const auto& [name, zoom] : {std::pair{"masks-pan-6", -6.}, {"masks-pan-3.5", -3.5}, {"masks-pan-1.5", -1.5}, {"masks-pan0", 0.}})
            print(bench.pan(name, x, y, zoom, 1500, 2, zoom < -5 ? 150 : 1500));
        canvas->setView(x, y, -1.5);
        print(bench.settle("masks-1.5"));
        window.masks()->showAll(false);
    }
    for (const auto drawing : {Settings::Drawing::Cpu, Settings::Drawing::Gpu}) {
        // the time without a chance to handle input is what the user feels as a hang
        QElapsedTimer total, gap;
        total.start(), gap.start();
        double longest = 0;
        const long before = canvas->lastFrame().number;
        window.apply({drawing});
        while (window.busy() || canvas->lastFrame().number == before) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
            longest = std::max(longest, double(gap.nsecsElapsed()) / 1e6);
            gap.restart();
            canvas->update();
            if (total.elapsed() > 30000) break;
        }
        print({{"switch_to", drawing == Settings::Drawing::Cpu ? "cpu" : "gpu"}, {"total_ms", round1(double(total.nsecsElapsed()) / 1e6)}, {"longest_hang_ms", round1(longest)}});
    }
    panel->showAll(false);
    print(bench.pan("image-only-pan-1.5", x, y, -1.5, 1500, 3, 2250));
    return 0;
}

}  // namespace cs
