# Building

## What is needed

- Linux, a C++20 compiler, CMake 3.25 or later, Ninja (or another generator)
- Qt 6.8 or later with Widgets, OpenGL, OpenGLWidgets and Test. Distributions often have an older
  one; Qt's own installer puts it into a folder of your choice.
- The headers of SQLite and OpenGL: `libsqlite3-dev` and `libgl-dev` on Debian and Ubuntu

c-blosc and earcut are downloaded while configuring, at the versions named in `CMakeLists.txt`.
This is the only step that needs the network.

## Build and run

    cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x/gcc_64
    cmake --build build
    ctest --test-dir build
    build/compass-studio-v2 SLIDE.zarr --all-annotations

The default build type is `RelWithDebInfo`: fast, and usable in a debugger. Do not measure speed with
a `Debug` build.

There is no slide in the repository. The tests and `make_pictures` make their own; see
[Testing](testing.md).

## If configuring fails

- **"Qt6Gui could not be found because dependency WrapOpenGL could not be found":** the OpenGL
  headers are missing.
- **"Could not find a package configuration file provided by Qt6":** `CMAKE_PREFIX_PATH` must be the
  folder that contains `lib/cmake/Qt6`.
- **No network:** give the sources of an earlier build with
  `-DFETCHCONTENT_SOURCE_DIR_BLOSC=` and `-DFETCHCONTENT_SOURCE_DIR_EARCUT=`.

## The package

    cd build && cpack

makes `compass-studio-v2_<version>_amd64.deb` with the Qt it was built with. It installs on the
distribution it was made on and later ones. More in [Releasing](releasing.md).
