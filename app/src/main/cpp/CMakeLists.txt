cmake_minimum_required(VERSION 3.22.1)

project(AndroidMiniPlayer LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# FFmpeg 预编译库位置
set(FFMPEG_ROOT
        "${CMAKE_CURRENT_LIST_DIR}/third_party/ffmpeg/${ANDROID_ABI}"
)

# 导入五个 FFmpeg 共享库
# ② 导入已经编译好的五个 FFmpeg 共享库
foreach(lib avutil swresample swscale avcodec avformat)

    add_library(${lib} SHARED IMPORTED)

    set_target_properties(${lib} PROPERTIES
            IMPORTED_LOCATION
            "${FFMPEG_ROOT}/lib/lib${lib}.so"
    )

endforeach()


# 编译自己的 JNI 共享库
add_library(player SHARED
        player_jni.cpp
        core/source/demuxer.cpp
        core/source/video_decoder.cpp
        core/source/video_renderer.cpp
        core/source/audio_decoder.cpp
        core/source/bounded_pcm_buffer.cpp
        core/source/audio_resampler.cpp
        core/audio/source/audio_pipeline.cpp
        player_core.cpp
        gl/egl_core.cpp
        gl/yuv_program.cpp
        gl/gl_video_renderer.cpp
)

# NDK r28c / libc++ 19：启用实验性 C++ 标准库功能
target_compile_options(player PRIVATE
        -fexperimental-library
)
target_link_options(player PRIVATE
        -fexperimental-library
)

# FFmpeg 头文件目录
target_include_directories(player PRIVATE
        "${FFMPEG_ROOT}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/core/audio/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/audio"

)

find_library(log-lib log) # Android Logcat
find_library(android-lib android) # ANativeWindow API
find_library(egl-lib EGL)
find_library(glesv2-lib GLESv2)

# 链接 FFmpeg
target_link_libraries(player PRIVATE
        avformat
        avcodec
        swscale
        swresample
        avutil
        ${log-lib}
        ${android-lib}
        ${egl-lib}
        ${glesv2-lib}
)