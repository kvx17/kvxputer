#include "eapol_count.h"

#include <cstdint>
#include <cstdio>

using kvx::redteam::count_eapol_in_buffer;

static int fail(const char* m) {
    std::printf("eapol_count_test: FAIL %s\n", m);
    return 1;
}

int main() {
    // Empty / single byte: nothing to match.
    if (count_eapol_in_buffer(nullptr, 0) != 0) return fail("empty");
    const uint8_t one[] = {0x88};
    if (count_eapol_in_buffer(one, 1) != 0) return fail("single byte");

    // Two clean EAPOL markers plus noise.
    const uint8_t data[] = {0x00, 0x88, 0x8e, 0x11, 0x22, 0x88, 0x8e, 0xff};
    if (count_eapol_in_buffer(data, sizeof(data)) != 2) return fail("two markers");

    // 0x88 as the very last byte must not read past the buffer or count.
    const uint8_t edge[] = {0x01, 0x8e, 0x88};
    if (count_eapol_in_buffer(edge, sizeof(edge)) != 0) return fail("trailing 0x88");

    // 0x8e without a preceding 0x88 is not a marker.
    const uint8_t nomatch[] = {0x8e, 0x88, 0x00, 0x8e};
    if (count_eapol_in_buffer(nomatch, sizeof(nomatch)) != 0) return fail("order matters");

    std::printf("eapol_count_test ok\n");
    return 0;
}
