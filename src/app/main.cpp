#include <QApplication>
#include <QCommandLineParser>
#include <QStyleFactory>
#include <cstdio>
#include <exception>

#include "app/bench.h"
#include "core/parallel.h"
#include "render/gpu_renderer.h"
#include "ui/main_window.h"

namespace {

void applyTheme(QApplication& app) {
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, 0xff24272c), p.setColor(QPalette::Base, 0xff1f2226), p.setColor(QPalette::AlternateBase, 0xff24272c);
    p.setColor(QPalette::Button, 0xff2d3137);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText}) p.setColor(role, 0xffdfe3e8);
    p.setColor(QPalette::PlaceholderText, 0xff8b939e), p.setColor(QPalette::ToolTipBase, 0xff2d3137);
    p.setColor(QPalette::Highlight, 0xff3d7eae), p.setColor(QPalette::HighlightedText, 0xffffffff), p.setColor(QPalette::Accent, 0xff4f9bd0);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) p.setColor(QPalette::Disabled, role, 0xff6b727c);
    app.setPalette(p);
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("compass-studio");
    QApplication::setApplicationName("compass-studio-v2");
    QApplication::setApplicationVersion("2.0.0-test");
    applyTheme(app);

    QCommandLineParser args;
    args.addHelpOption();
    args.addVersionOption();
    args.addPositionalArgument("image", "A COMPASS image (.zarr folder).", "[image]");
    args.addPositionalArgument("annotations", "Annotation stores (.ann.sqlite).", "[annotations…]");
    args.addOption({"renderer", "Draw with cpu, gpu or auto (the GPU if there is one).", "name", "auto"});
    args.addOption({"all-annotations", "Also add the annotation stores named after the image."});
    args.addOption({"threads", "Threads for drawing.", "n"});
    args.addOption({"bench", "Play the test views, print times and quit."});
    args.addOption({"shots", "With --bench: save a picture per view here.", "folder"});
    args.process(app);

    if (args.isSet("threads")) cs::setParallelThreads(args.value("threads").toInt());
    const std::string device = cs::GpuRenderer::findDevice();
    const QString wanted = args.value("renderer");
    const bool gpu = wanted == "gpu" || (wanted == "auto" && !device.empty());
    std::fprintf(stderr, "drawing on the %s%s%s\n", gpu ? "GPU" : "CPU", gpu ? ": " : "", gpu ? device.c_str() : "");

    cs::MainWindow window(gpu ? cs::Canvas::Renderer::Gpu : cs::Canvas::Renderer::Cpu, device);
    window.show();
    const auto files = args.positionalArguments();
    if (!files.isEmpty() && window.openImage(files[0].toStdString())) {
        for (const auto& f : files.mid(1)) window.openAnnotation(f.toStdString());
        if (args.isSet("all-annotations")) std::fprintf(stderr, "%d annotation stores added\n", window.openAllAnnotations());
    }
    if (args.isSet("bench")) return cs::runBench(window, args.value("shots"));
    return QApplication::exec();
}
