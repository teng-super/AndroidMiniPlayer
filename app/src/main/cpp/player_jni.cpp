#include <jni.h>
#include <cstdio>
#include "core/include/log.h"
#include "core/include/ffmpeg_error.h"

extern "C" {
#include <libavutil/avutil.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

extern "C"
JNIEXPORT jstring JNICALL
Java_com_example_androidminiplayer_MainActivity_nativeFFmpegBanner(
        JNIEnv* env,
        jobject thiz
) {
    char buffer[256];

    std::snprintf(
            buffer,
            sizeof(buffer),
            "FFmpeg %s | format=%u codec=%u util=%u scale=%u resample=%u",
            av_version_info(),
            avformat_version(),
            avcodec_version(),
            avutil_version(),
            swscale_version(),
            swresample_version()
    );

    LOGD("FFmpeg JNI banner invoked: %s", av_version_info());
    return env->NewStringUTF(buffer);
}