// SPDX-License-Identifier: GPL-2.0-only
#pragma once

namespace vrx {

// FFmpeg errors go to the log: why an encoder did not open or a file is not written. Its other messages go nowhere
void listen_to_ffmpeg();

}  // namespace vrx
