#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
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
    std::string example; // empty if none
    std::vector<std::string> synonyms;
    std::vector<std::string> antonyms;
};

struct Entry {
    std::string lemma;
    std::string pronunciation; // ASCII respelling; empty if no CMU
    std::string sam_phonemes;  // empty if no clean CMU→SAM mapping
    std::vector<Sense> senses;
    uint32_t frequency_rank{0};          // DCT2 only; 0 if unknown
    std::vector<std::string> translations; // into pack translation_lang
};

// Load once from active DCT2 pack, else install / build / sibling DCT1 paths.
bool ensure_loaded();
void set_blob_path(const std::string& path); // tests / override; empty clears
void reload();                               // drop caches and re-resolve active pack / DCT1

bool loaded();
bool empty(); // loaded but lemma_count == 0, or not loaded
uint32_t lemma_count();
bool using_pack(); // true when an active DCT2 pack is serving lookups

// Case-/diacritic-folded exact match. Returns false if missing / empty blob.
bool exact(const std::string& lemma, Entry& out);
// Exact in a specific installed pack id (es-lite), without changing the primary.
bool exact_in_pack(const std::string& pack_id, const std::string& lemma, Entry& out);

// Folded translation gloss → lemma for a pack (for Word-mode reverse lookup).
std::unordered_map<std::string, std::string> translation_index(const std::string& pack_id);

struct CrossHit {
    std::string pack_id;
    std::string lang;
    std::string name_en;
    Entry entry;
};
// Look up the same folded lemma in packs marked cross-lang (skips primary).
std::vector<CrossHit> cross_lookups(const std::string& lemma);

// Prefix matches (folded), up to `limit`. Sorted by lemma / key.
std::vector<std::string> prefix(const std::string& query, int limit = 20);

// Edit-distance suggestions (bounded).
std::vector<std::string> suggest(const std::string& query, int limit = 5);

// DCT2: lemmas with frequency_rank <= max_rank (0 = uncapped), optional POS.
std::vector<std::string> lemmas_by_freq(uint32_t max_rank, char pos_or_0, int limit);
// Same pool from a specific installed pack id — does not use search prefs / active pack.
std::vector<std::string> lemmas_by_freq_in_pack(const std::string& pack_id, uint32_t max_rank,
                                                char pos_or_0, int limit);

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

// Credit dialog: WordNet path for DCT1, pack attribution for DCT2.
std::string license_path_hint();
std::string credit_title();
std::string credit_body();

// Active pack language code (empty when on DCT1).
std::string active_lang_code();
std::string active_tier_name(); // "lite" / "full" / ""

// Diacritic-stripping fold used for pack keys and Languages filter.
std::string fold_key(const std::string& s);

} // namespace tools::dictionary
