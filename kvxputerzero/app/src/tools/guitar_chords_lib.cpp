#include "guitar_chords_lib.h"

#include "i18n.h"

namespace tools::guitar {
namespace {

const char* kRootNames[12] = {"C", "C#", "D", "D#", "E", "F", // i18n-ignore: note names
                              "F#", "G", "G#", "A", "A#", "B"}; // i18n-ignore: note names

struct Quality {
    const char* shortName;
    const char* longName;
    int8_t eshape[6];  // E-shape offsets from the barre fret; -2 = N/A, -1 = mute
    int8_t ashape[6];  // A-shape offsets (string 0 muted); -2 = N/A, -1 = mute
};

// Offsets are relative to the index-finger barre fret. String order is
// low-E, A, D, G, B, high-e. See the open E / A chord families.
const Quality kQualities[] = {
    {"maj", NC_("chord", "Major"), {0, 2, 2, 1, 0, 0}, {-1, 0, 2, 2, 2, 0}},
    {"m", NC_("chord", "Minor"), {0, 2, 2, 0, 0, 0}, {-1, 0, 2, 2, 1, 0}},
    {"7", NC_("chord", "Dom 7th"), {0, 2, 0, 1, 0, 0}, {-1, 0, 2, 0, 2, 0}},
    {"m7", NC_("chord", "Minor 7th"), {0, 2, 0, 0, 0, 0}, {-1, 0, 2, 0, 1, 0}},
    {"maj7", NC_("chord", "Major 7th"), {0, 2, 1, 1, 0, 0}, {-1, 0, 2, 1, 2, 0}},
    {"sus2", NC_("chord", "Sus 2"), {0, 2, 4, 4, 0, 0}, {-1, 0, 2, 2, 0, 0}},
    {"sus4", NC_("chord", "Sus 4"), {0, 2, 2, 2, 0, 0}, {-1, 0, 2, 2, 3, 0}},
    {"6", NC_("chord", "Sixth"), {0, 2, 2, 1, 2, 0}, {-1, 0, 2, 2, 2, 2}},
    {"m6", NC_("chord", "Minor 6th"), {0, 2, 2, 0, 2, 0}, {-1, 0, 2, 2, 1, 2}},
    {"dim", NC_("chord", "Diminished"), {-2, -2, -2, -2, -2, -2}, {-1, 0, 1, 2, 1, -1}},
    {"aug", NC_("chord", "Augmented"), {0, 3, 2, 1, 1, 0}, {-1, 0, 3, 2, 2, -1}},
    {"5", NC_("chord", "Power 5"), {0, 2, -1, -1, -1, -1}, {-1, 0, 2, -1, -1, -1}},
};
constexpr int kQualityCount = static_cast<int>(sizeof(kQualities) / sizeof(kQualities[0]));

// Open string notes, low-E .. high-e, as semitones (C=0).
const int kOpenNote[6] = {4, 9, 2, 7, 11, 4};

// Familiar open chords. root, quality, frets, fingers.
struct OpenChord {
    int8_t root;
    int8_t quality;
    int8_t fret[6];
    int8_t finger[6];
};
const OpenChord kOpen[] = {
    // Major
    {0, 0, {-1, 3, 2, 0, 1, 0}, {0, 3, 2, 0, 1, 0}},     // C
    {2, 0, {-1, -1, 0, 2, 3, 2}, {0, 0, 0, 1, 3, 2}},    // D
    {4, 0, {0, 2, 2, 1, 0, 0}, {0, 2, 3, 1, 0, 0}},      // E
    {7, 0, {3, 2, 0, 0, 0, 3}, {3, 2, 0, 0, 0, 4}},      // G
    {9, 0, {-1, 0, 2, 2, 2, 0}, {0, 0, 1, 2, 3, 0}},     // A
    // Minor
    {2, 1, {-1, -1, 0, 2, 3, 1}, {0, 0, 0, 2, 3, 1}},    // Dm
    {4, 1, {0, 2, 2, 0, 0, 0}, {0, 2, 3, 0, 0, 0}},      // Em
    {9, 1, {-1, 0, 2, 2, 1, 0}, {0, 0, 2, 3, 1, 0}},     // Am
    // Dom 7
    {0, 2, {-1, 3, 2, 3, 1, 0}, {0, 3, 2, 4, 1, 0}},     // C7
    {2, 2, {-1, -1, 0, 2, 1, 2}, {0, 0, 0, 2, 1, 3}},    // D7
    {4, 2, {0, 2, 0, 1, 0, 0}, {0, 2, 0, 1, 0, 0}},      // E7
    {7, 2, {3, 2, 0, 0, 0, 1}, {3, 2, 0, 0, 0, 1}},      // G7
    {9, 2, {-1, 0, 2, 0, 2, 0}, {0, 0, 2, 0, 3, 0}},     // A7
    {11, 2, {-1, 2, 1, 2, 0, 2}, {0, 2, 1, 3, 0, 4}},    // B7
    // Major 7
    {0, 4, {-1, 3, 2, 0, 0, 0}, {0, 3, 2, 0, 0, 0}},     // Cmaj7
    {2, 4, {-1, -1, 0, 2, 2, 2}, {0, 0, 0, 1, 1, 1}},    // Dmaj7
    {4, 4, {0, 2, 1, 1, 0, 0}, {0, 3, 1, 2, 0, 0}},      // Emaj7
    {9, 4, {-1, 0, 2, 1, 2, 0}, {0, 0, 2, 1, 3, 0}},     // Amaj7
    // Minor 7
    {2, 3, {-1, -1, 0, 2, 1, 1}, {0, 0, 0, 2, 1, 1}},    // Dm7
    {4, 3, {0, 2, 0, 0, 0, 0}, {0, 2, 0, 0, 0, 0}},      // Em7
    {9, 3, {-1, 0, 2, 0, 1, 0}, {0, 0, 2, 0, 1, 0}},     // Am7
};
constexpr int kOpenCount = static_cast<int>(sizeof(kOpen) / sizeof(kOpen[0]));

const OpenChord* find_open(int root, int quality) {
    for (int i = 0; i < kOpenCount; ++i)
        if (kOpen[i].root == root && kOpen[i].quality == quality) return &kOpen[i];
    return nullptr;
}

// Turn a relative offset pattern anchored at barre fret `bf` into a Shape.
// `rootStr` is the string the root sits on (0 = low E, 1 = A). Fills fingers
// with a barre + sequential assignment.
Shape from_pattern(const int8_t off[6], int bf, const char* voicing) {
    Shape s{};
    s.voicing = voicing;
    for (int i = 0; i < 6; ++i) {
        if (off[i] <= -2) {  // shape has no note here but pattern is valid elsewhere
            s.fret[i] = -1;
            s.finger[i] = 0;
        } else if (off[i] == -1) {
            s.fret[i] = -1;
            s.finger[i] = 0;
        } else {
            s.fret[i] = static_cast<int8_t>(bf + off[i]);
            s.finger[i] = 0;
        }
    }
    // Barre: index finger across every string fretted exactly at bf (bf > 0).
    s.barre_fret = 0;
    s.barre_lo = s.barre_hi = -1;
    if (bf > 0) {
        int lo = -1, hi = -1;
        for (int i = 0; i < 6; ++i) {
            if (s.fret[i] == bf) {
                if (lo < 0) lo = i;
                hi = i;
            }
        }
        if (lo >= 0 && hi > lo) {
            s.barre_fret = static_cast<int8_t>(bf);
            s.barre_lo = static_cast<int8_t>(lo);
            s.barre_hi = static_cast<int8_t>(hi);
        }
    }
    // Fingers: barred strings -> 1; remaining fretted strings -> 2,3,4 by fret.
    int next = (s.barre_fret > 0) ? 2 : 1;
    // Assign lower frets first so the index-equivalent sits nearest the nut.
    for (int targetFret = bf; targetFret <= bf + 5 && next <= 4; ++targetFret) {
        for (int i = 0; i < 6; ++i) {
            if (s.fret[i] <= 0) continue;
            if (s.barre_fret > 0 && s.fret[i] == s.barre_fret) {
                s.finger[i] = 1;
                continue;
            }
            if (s.fret[i] == targetFret && s.finger[i] == 0) {
                s.finger[i] = static_cast<int8_t>(next < 4 ? next : 4);
                ++next;
            }
        }
    }
    if (s.barre_fret > 0) {
        for (int i = 0; i < 6; ++i)
            if (s.fret[i] == s.barre_fret) s.finger[i] = 1;
    }
    return s;
}

const char* note_name(int semitone) { return kRootNames[((semitone % 12) + 12) % 12]; }

}  // namespace

int root_count() { return 12; }
int quality_count() { return kQualityCount; }

const char* root_name(int root) { return kRootNames[((root % 12) + 12) % 12]; }
const char* quality_short(int quality) {
    if (quality < 0 || quality >= kQualityCount) quality = 0;
    return kQualities[quality].shortName;
}
const char* quality_long(int quality) {
    if (quality < 0 || quality >= kQualityCount) quality = 0;
    return kQualities[quality].longName;
}

void shape_notes(const Shape& s, const char* out[6]) {
    for (int i = 0; i < 6; ++i) {
        if (s.fret[i] < 0) {
            out[i] = "";
        } else {
            out[i] = note_name(kOpenNote[i] + s.fret[i]);
        }
    }
}

int voicings(int root, int quality, Shape* out, int max) {
    if (max <= 0) return 0;
    root = ((root % 12) + 12) % 12;
    if (quality < 0 || quality >= kQualityCount) quality = 0;
    const Quality& q = kQualities[quality];
    int n = 0;

    // 1) Familiar open chord, if one exists.
    const OpenChord* open = find_open(root, quality);
    if (open) {
        Shape s{};
        s.voicing = NC_("chord", "Open");
        s.barre_fret = 0;
        s.barre_lo = s.barre_hi = -1;
        for (int i = 0; i < 6; ++i) {
            s.fret[i] = open->fret[i];
            s.finger[i] = open->finger[i];
        }
        out[n++] = s;
        if (n >= max) return n;
    }

    // 2) E-shape barre (root on low-E string).
    if (q.eshape[0] > -2) {
        const int bf = ((root - kOpenNote[0]) % 12 + 12) % 12;
        // Skip the open E position when an override already covers it.
        if (!(bf == 0 && open)) {
            out[n++] = from_pattern(q.eshape, bf, bf == 0 ? NC_("chord", "Open") : NC_("chord", "E-shape"));
            if (n >= max) return n;
        }
    }

    // 3) A-shape barre (root on A string).
    if (q.ashape[1] > -2) {
        const int bf = ((root - kOpenNote[1]) % 12 + 12) % 12;
        if (!(bf == 0 && open)) {
            out[n++] = from_pattern(q.ashape, bf, bf == 0 ? NC_("chord", "Open") : NC_("chord", "A-shape"));
            if (n >= max) return n;
        }
    }

    // Guarantee at least one shape.
    if (n == 0) {
        const int bf = ((root - kOpenNote[1]) % 12 + 12) % 12;
        out[n++] = from_pattern(q.ashape, bf, NC_("chord", "A-shape"));
    }
    return n;
}

}  // namespace tools::guitar
