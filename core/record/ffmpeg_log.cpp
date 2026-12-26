// SPDX-License-Identifier: GPL-2.0-only
#include "record/ffmpeg_log.h"

extern "C" {
#include <libavutil/log.h>
}

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <string>

#include "log/log.h"

namespace vrx {
namespace {

void tell(void *context, int level, const char *format, va_list args) {
    if ((level & 0xff) > AV_LOG_ERROR) return;
    thread_local std::string text;  // a message may arrive in parts
    if (text.empty()) {
        const AVClass *const kind = context ? *static_cast<const AVClass *const *>(context) : nullptr;
        text = "ffmpeg: " + (kind ? std::string(kind->item_name ? kind->item_name(context) : kind->class_name) + ": " : "");
    }
    char part[600];
    const int length = std::vsnprintf(part, sizeof part, format, args);
    text.append(part, static_cast<size_t>(std::clamp(length, 0, static_cast<int>(sizeof part) - 1)));
    if (!text.ends_with('\n') && text.size() < 2000) return;
    log::line(text);
    text.clear();
}

}  // namespace

void listen_to_ffmpeg() { av_log_set_callback(tell); }

}  // namespace vrx
