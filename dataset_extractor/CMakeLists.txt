cmake_minimum_required(VERSION 3.0.2)

find_library(turbojpeg-lib turbojpeg)
find_library(png-lib png)
find_package(OpenCV REQUIRED)
find_package(Threads REQUIRED)
set(CMAKE_CXX_STANDARD 17)

include_directories(
    ../common
    ../engine
    ../third_party/glm
    ../third_party/poisson/include
)

add_executable(
    dataset_extractor
    ../common/data/dataset.cc
    ../common/data/depthmap.cc
    ../common/data/file3d.cc
    ../common/data/image.cc
    ../common/data/mesh.cc
    ../common/editor/rasterizer.cc
    ../common/exporter/csvposes.cc
    ../common/exporter/depthmaps.cc
    ../common/exporter/exporter.cc
    ../common/exporter/floorpln.cc
    ../common/exporter/ply.cc
    ../common/gl/camera.cc
    ../common/postproc/poisson.cc
    ../common/postproc/texturize.cc
    ../engine/align.cc
    ../engine/atlas.cc
    ../engine/engine.cc
    ../engine/mesh.cc
    ../engine/photo_align.cc
    ../engine/simplify.cc
    ../engine/texture.cc
    ../engine/texture_file.cc
    ../third_party/poisson/CmdLineParser.cpp
    ../third_party/poisson/Factor.cpp
    ../third_party/poisson/Geometry.cpp
    ../third_party/poisson/MarchingCubes.cpp
    ../third_party/poisson/PlyFile.cpp
    ../third_party/poisson/PoissonRecon.cpp
    app.cpp
)

target_link_libraries(
    dataset_extractor
    png
    turbojpeg
    Threads::Threads
    ${OpenCV_LIBS}
)
