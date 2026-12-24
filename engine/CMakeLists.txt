# Parallax's own reconstruction engine: a static library plus its tests. See README.md.
cmake_minimum_required(VERSION 3.21)
project(parallax_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Threads REQUIRED)

add_library(parallax_engine STATIC engine.cc mesh.cc align.cc depth_points.cc live.cc
            texture.cc atlas.cc simplify.cc texture_file.cc photo_align.cc)
target_include_directories(parallax_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
                           ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/glm)
target_link_libraries(parallax_engine PUBLIC Threads::Threads)

enable_testing()
add_executable(engine_test tests/engine_test.cc)
target_link_libraries(engine_test PRIVATE parallax_engine Threads::Threads)
add_test(NAME engine_test COMMAND engine_test)
add_executable(texture_test tests/texture_test.cc)
target_link_libraries(texture_test PRIVATE parallax_engine)
add_test(NAME texture_test COMMAND texture_test)

# Dataset replay (tools/engine_eval), if libjpeg is there
find_package(JPEG QUIET)
if(JPEG_FOUND)
  add_executable(eval_parallax ../tools/engine_eval/src/eval_parallax.cc)
  target_link_libraries(eval_parallax PRIVATE parallax_engine JPEG::JPEG Threads::Threads)
  add_executable(holdout ../tools/engine_eval/src/holdout.cc)
  target_link_libraries(holdout PRIVATE parallax_engine)
  find_package(PNG QUIET)
  if(PNG_FOUND)
    add_executable(eval_texture ../tools/engine_eval/src/eval_texture.cc)
    target_link_libraries(eval_texture PRIVATE parallax_engine JPEG::JPEG PNG::PNG)
    if(WIN32)
      target_link_libraries(eval_texture PRIVATE psapi)
    endif()
  endif()
  if(WIN32)
    target_link_libraries(eval_parallax PRIVATE psapi)
    target_link_libraries(holdout PRIVATE psapi)
  endif()
endif()
