#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tools::dictionary {

enum class Pos : char {
    Noun = 'n',
    Verb = 'v',
    Adj = 'a',
    Adv = 'r',
};

struct Sense {
    Pos pos{Pos::Noun};
    std::string definition;
    std::string example;              // empty if none
    std::vector<std::string> synonyms;
    std::vector<std::string> antonyms;
};

struct Entry {
    std::string lemma;
    std::string pronunciation; // ASCII respelling; empty if no CMU
    std::string sam_phonemes;  // empty if no clean CMU→SAM mapping
    std::vector<Sense> senses;
};

// Load once from install / build / sibling paths (OUI-style). Soft-fails.
bool ensure_loaded();
void set_blob_path(const std::string& path); // tests / override; empty clears

bool loaded();
bool empty(); // loaded but lemma_count == 0, or not loaded
uint32_t lemma_count();

// Case-folded exact match. Returns false if missing / empty blob.
bool exact(const std::string& lemma, Entry& out);

// Prefix matches (case-folded), up to `limit`. Sorted by lemma.
std::vector<std::string> prefix(const std::string& query, int limit = 20);

// Edit-distance suggestions over the first-letter bucket (+ bounded scan).
std::vector<std::string> suggest(const std::string& query, int limit = 5);

// ARPAbet phone tokens → ASCII syllable respelling (AM-ber). Stress digit on
// vowels; primary-stress syllable fully UPPER. Empty input → empty string.
std::string arpa_to_respelling(const std::vector<std::string>& phones);

// ARPAbet → SAM phoneme text for SamVoice::phonetic. Empty if any phone
// cannot be mapped cleanly.
std::string arpa_to_sam(const std::vector<std::string>& phones);

// --- Persistence under ~/kvxputer/dictionary/ ---

std::vector<std::string> load_recent();
void remember_lookup(const std::string& lemma); // newest first, max 30

std::string load_last_query();
void save_last_query(const std::string& query);

std::vector<std::string> load_bookmarks();
bool is_bookmarked(const std::string& lemma);
void add_bookmark(const std::string& lemma);
void remove_bookmark(const std::string& lemma);

// Installed WordNet license path hint for the credit dialog (may be empty).
std::string license_path_hint();

} // namespace tools::dictionary
