#include "audio.h"

#include <cstdio>
#include <string>

namespace {

int fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return 1;
}

} // namespace

int main() {
    const std::string alsa = platform::raw_pcm_player(22050, false);
    if (alsa != "aplay -q -t raw -f S16_LE -r 22050 -c 1 2>/dev/null") return fail("alsa pipe");

    const std::string pulse = platform::raw_pcm_player(22050, true);
    if (pulse.find("pacat") == std::string::npos || pulse.find("aplay") != std::string::npos)
        return fail("pulse pipe");

    const std::string file = platform::raw_pcm_file_cmd(8000, "/tmp/t.raw", false, false);
    if (file != "aplay -q -t raw -f S16_LE -r 8000 -c 1 /tmp/t.raw 2>&1") return fail("alsa file");

    const std::string bg = platform::raw_pcm_file_cmd(8000, "/tmp/t.raw", true, false);
    if (bg != "aplay -q -t raw -f S16_LE -r 8000 -c 1 /tmp/t.raw >/dev/null 2>&1 &")
        return fail("alsa background");

    const std::string gfile = platform::raw_pcm_file_cmd(8000, "/tmp/t.raw", false, true);
    if (gfile.find("pacat") == std::string::npos || gfile.find("aplay") != std::string::npos)
        return fail("pulse file");

    if (platform::wav_play_cmd("/tmp/a.wav", false) != "aplay -q \"/tmp/a.wav\" 2>&1")
        return fail("alsa wav");
    if (platform::wav_play_cmd("/tmp/a.wav", true).find("paplay") == std::string::npos)
        return fail("pulse wav");

    const std::string cap = platform::pcm_capture_cmd(16000, 1, "/tmp/c.raw", false);
    if (cap != "arecord -q -t raw -f S16_LE -r 16000 -c 1 -d 1 /tmp/c.raw 2>&1")
        return fail("alsa capture");
    const std::string gcap = platform::pcm_capture_cmd(16000, 1, "/tmp/c.raw", true);
    if (gcap.find("parec") == std::string::npos || gcap.find("arecord") != std::string::npos)
        return fail("pulse capture");
    return 0;
}
