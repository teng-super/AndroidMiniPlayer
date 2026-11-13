#pragma once

#include <string>

extern "C" {
#include "libavutil/error.h"
}

namespace mp {

    inline std::string AvErr(int err) {
        char buffer[AV_ERROR_MAX_STRING_SIZE]{};

        av_strerror(err, buffer, sizeof(buffer));

        return buffer;
    }

}