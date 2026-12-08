# Desktop harness that replays Parallax scan datasets into candidate reconstruction engines.
# Not part of the Android app. See README.md (fetch_deps.ps1, vcpkg, build, run).
cmake_minimum_required(VERSION 3.21)
project(parallax_engine_eval LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(DEPS ${CMAKE_CURRENT_SOURCE_DIR}/deps)
set(REPO ${CMAKE_CURRENT_SOURCE_DIR}/../..)
if(MSVC)
  add_compile_options(/utf-8 /bigobj /Zc:__cplusplus /wd4068 /wd4244 /wd4267 /wd4305 /wd4996)
  add_compile_definitions(_USE_MATH_DEFINES NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs)

# --- candidate 2: the CalculatedCausality fork's open core (Apache-2.0) ---------------------------
add_library(fork_core STATIC ${DEPS}/cc_fork/reconstruction/core.cc)
target_include_directories(fork_core PUBLIC
  ${DEPS}/cc_fork/reconstruction
  ${DEPS}/cc_fork/third_party/tango_3d_reconstruction/include)
if(WIN32)
  # POSIX shim for paging_store.h (mkstemp/pread/pwrite/fcntl); see src/compat/unistd.h
  target_include_directories(fork_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/compat)
endif()
# the app's GLM 0.9 (third_party/glm), as the app and the fork build with
target_include_directories(fork_core PUBLIC ${REPO}/third_party/glm)

add_executable(eval_fork src/eval_fork.cc)
target_link_libraries(eval_fork PRIVATE fork_core ${OpenCV_LIBS})
if(WIN32)
  target_link_libraries(eval_fork PRIVATE psapi)
endif()

# --- candidate 1: supereight2 (BSD-3-Clause) ------------------------------------------------------
option(ENGINE_EVAL_SE2 "Build the supereight2 harness" ON)
if(ENGINE_EVAL_SE2)
  set(SE_TEST OFF CACHE BOOL "" FORCE)
  set(SE_APP OFF CACHE BOOL "" FORCE)
  # MSVC's OpenMP 2.0 rejects supereight2's "declare reduction"; speed is not judged here
  set(SE_OPENMP OFF CACHE BOOL "" FORCE)
  add_subdirectory(${DEPS}/supereight2 ${CMAKE_BINARY_DIR}/supereight2 EXCLUDE_FROM_ALL)
  add_executable(eval_se2 src/eval_se2.cc)
  target_link_libraries(eval_se2 PRIVATE SRL::Supereight2 ${OpenCV_LIBS})
  if(WIN32)
    target_link_libraries(eval_se2 PRIVATE psapi)
  endif()
endif()
