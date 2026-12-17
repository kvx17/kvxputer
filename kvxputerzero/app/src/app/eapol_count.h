#pragma once

#include <cstddef>
#include <cstdint>

// Count EAPOL (802.1X) frames in a capture by scanning for the EAPOL ethertype
// 0x888e byte-pair. Extension-agnostic (works on pcap and pcapng raw bytes); used
// to gauge how many WPA handshake frames a capture holds. Header-only so it can be
// unit-tested without pulling in the whole app.
namespace kvx::redteam {

inline int count_eapol_in_buffer(const uint8_t* buf, size_t n) {
    int hits = 0;
    for (size_t i = 0; i + 1 < n; ++i) {
        if (buf[i] == 0x88 && buf[i + 1] == 0x8e) ++hits;
    }
    return hits;
}

}  // namespace kvx::redteam
