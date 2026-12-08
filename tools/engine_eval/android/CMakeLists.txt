# Android arm64 compile check (NDK r28c) for both candidate cores: does each build as a shared
# library with the app's toolchain settings (C++17, OpenMP, 16 KB pages), and what does it pull in?
# Not part of the app build. See build_android.ps1.
cmake_minimum_required(VERSION 3.21)
project(engine_eval_android LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(EVAL ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(REPO ${EVAL}/../..)
add_link_options(-Wl,-z,max-page-size=16384)

# --- fork core: plain C++ + GLM (the app's), no other dependency -----------------------------------
add_library(fork_core_android SHARED ${EVAL}/deps/cc_fork/reconstruction/core.cc)
target_include_directories(fork_core_android PRIVATE
  ${EVAL}/deps/cc_fork/reconstruction
  ${EVAL}/deps/cc_fork/third_party/tango_3d_reconstruction/include
  ${REPO}/third_party/glm)
target_link_libraries(fork_core_android PRIVATE log)

# --- supereight2: Eigen + Boost.Pool (headers), OpenCV = the app's bundled OpenCV 4.5.1 -------------
# OpenCV: tiny config module pointing at third_party/opencv (the app links the same static libs)
set(OpenCV_DIR ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
set(SE_TEST OFF CACHE BOOL "" FORCE)
set(SE_APP OFF CACHE BOOL "" FORCE)
set(SE_OPENMP ON CACHE BOOL "" FORCE)
add_subdirectory(${EVAL}/deps/supereight2 ${CMAKE_BINARY_DIR}/supereight2 EXCLUDE_FROM_ALL)
# A shared library that instantiates what the app would use: colour TSDF, single and multi-res,
# pinhole depth + colour integration and meshing.
add_library(se2_probe SHARED ${CMAKE_CURRENT_SOURCE_DIR}/se2_probe.cc)
target_link_libraries(se2_probe PRIVATE SRL::Supereight2 log)
