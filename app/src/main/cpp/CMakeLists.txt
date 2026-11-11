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
)

# FFmpeg 头文件目录
target_include_directories(player PRIVATE
        "${FFMPEG_ROOT}/include"
)

# 链接 FFmpeg
target_link_libraries(player PRIVATE
        avformat
        avcodec
        swscale
        swresample
        avutil
)