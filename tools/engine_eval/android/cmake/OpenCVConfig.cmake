# Minimal OpenCV package config for the Android compile check: the app's bundled OpenCV 4.5.1
# (third_party/opencv: headers + arm64-v8a static libraries).
get_filename_component(_ocv "${CMAKE_CURRENT_LIST_DIR}/../../../../third_party/opencv" ABSOLUTE)
set(OpenCV_FOUND TRUE)
set(OpenCV_VERSION 4.5.1)
set(OpenCV_INCLUDE_DIRS "${_ocv}/include")
set(_libs "${_ocv}/libs/${ANDROID_ABI}")
set(OpenCV_LIBS
  "${_libs}/libopencv_imgcodecs.a" "${_libs}/libopencv_imgproc.a" "${_libs}/libopencv_core.a"
  "${_libs}/liblibjpeg-turbo.a" "${_libs}/liblibpng.a" "${_libs}/liblibtiff.a" "${_libs}/liblibwebp.a"
  "${_libs}/liblibopenjp2.a" "${_libs}/libIlmImf.a" "${_libs}/libtegra_hal.a" "${_libs}/libcpufeatures.a"
  "${_libs}/libittnotify.a" "${_libs}/libtbb.a" z dl m)
foreach(_l ${OpenCV_LIBS})
  if(IS_ABSOLUTE "${_l}" AND NOT EXISTS "${_l}")
    list(REMOVE_ITEM OpenCV_LIBS "${_l}")
  endif()
endforeach()
