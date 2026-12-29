#include "app/command_line.h"

#include <QCommandLineParser>

namespace cs {

void addOptions(QCommandLineParser& args) {
    args.addHelpOption();
    args.addVersionOption();
    args.addPositionalArgument("image", "A COMPASS image (.zarr folder).", "[image]");
    args.addPositionalArgument("annotations", "Annotation stores (.ann.sqlite) and masks (.map.zarr).", "[annotations…]");
    args.addOption({"renderer", "Draw with cpu, gpu or auto (the GPU if there is one), instead of the saved setting.", "name"});
    args.addOption({"all-annotations", "Also add the annotation stores named after the image."});
    args.addOption({"threads", "Threads for drawing.", "n"});
    args.addOption({"bench", "Play the test views, print times and quit."});
    args.addOption({"shots", "With --bench: save a picture per view here.", "folder"});
}

}  // namespace cs
