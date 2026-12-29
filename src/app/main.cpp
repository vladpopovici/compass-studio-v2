#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <cstdio>
#include <exception>

#include "app/bench.h"
#include "app/command_line.h"
#include "core/parallel.h"
#include "render/gpu_renderer.h"
#include "ui/main_window.h"
#include "ui/theme.h"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("compass-studio");
    QApplication::setApplicationName("compass-studio-v2");
    QApplication::setApplicationVersion(COMPASS_STUDIO_VERSION);
    QGuiApplication::setDesktopFileName("compass-studio-v2");
    QApplication::setWindowIcon(QIcon(":/compass-studio-v2.png"));
    cs::applyTheme(app);

    QCommandLineParser args;
    cs::addOptions(args);
    args.process(app);

    if (args.isSet("threads")) cs::setParallelThreads(args.value("threads").toInt());
    const std::string device = cs::GpuRenderer::findDevice();
    auto settings = cs::Settings::load();
    if (const QString wanted = args.value("renderer"); !wanted.isEmpty())
        settings.drawing = wanted == "gpu"   ? cs::Settings::Drawing::Gpu
                           : wanted == "cpu" ? cs::Settings::Drawing::Cpu
                                             : cs::Settings::Drawing::Automatic;
    cs::MainWindow window(settings, device);
    const bool gpu = window.canvas()->renderer() == cs::Canvas::Renderer::Gpu;
    std::fprintf(stderr, "drawing on the %s%s%s\n", gpu ? "GPU" : "CPU", gpu ? ": " : "", gpu ? device.c_str() : "");
    window.show();
    const auto files = args.positionalArguments();
    if (!files.isEmpty() && window.openImage(files[0].toStdString())) {
        for (const auto& f : files.mid(1)) cs::LabelMap::isName(f.toStdString()) ? window.openMask(f.toStdString()) : window.openAnnotation(f.toStdString());
        if (args.isSet("all-annotations")) std::fprintf(stderr, "%d annotation stores added\n", window.openAllAnnotations(window.annotationFolder()));
    }
    if (args.isSet("bench")) return cs::runBench(window, args.value("shots"));
    return QApplication::exec();
}
