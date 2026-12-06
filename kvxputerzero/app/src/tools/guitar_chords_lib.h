#pragma once

#include <cstdint>

// Guitar chord shapes for the Guitar Chords app (kvxputer zero only).
//
// Chords are built from movable barre shapes (E-shape rooted on the low-E
// string, A-shape rooted on the A string) so every root x quality combination
// yields a correct, playable fingering. Familiar open "cowboy" chords are kept
// as overrides so common keys show the shape a player expects.
namespace tools::guitar {

// One fretting of a chord across the six strings, low-E (index 0) to high-e (5).
struct Shape {
    // Absolute fret per string: -1 = muted (x), 0 = open (o), >=1 = fret.
    int8_t fret[6];
    // Finger per string: 0 = none/unknown, 1-4 = index..pinky.
    int8_t finger[6];
    // Optional index-finger barre. barre_fret 0 = none; otherwise the fret the
    // barre sits on, spanning string indices [barre_lo, barre_hi].
    int8_t barre_fret;
    int8_t barre_lo;
    int8_t barre_hi;
    const char* voicing;  // "Open", "E-shape", "A-shape"
};

int root_count();     // 12 (C .. B)
int quality_count();  // number of chord qualities

const char* root_name(int root);        // "C", "C#", ... "B"
const char* quality_short(int quality);  // "maj", "m", "7", ...
const char* quality_long(int quality);   // "Major", "Minor", ...

// Semitone note names for each fretted/open string of the shape, low->high.
// Fills out[6]; muted strings get an empty string "".
void shape_notes(const Shape& s, const char* out[6]);

// Fill `out` with up to `max` voicings for (root, quality), most familiar
// first. Returns the count written (>=1).
int voicings(int root, int quality, Shape* out, int max);

}  // namespace tools::guitar
