#pragma once

#include "dictionary.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace tools::dictionary::dct2 {

struct PackMeta {
    std::string lang;
    std::string translation_lang;
    std::string name_en;
    std::string name_native;
    std::string attribution;
    uint32_t pack_version{0};
    uint32_t word_count{0};
    uint8_t tier{0};
};

// Diacritic-stripping fold shared with DCT2 index keys.
std::string fold_key(const std::string& s);

bool open_pack(const std::string& path);
void close_pack();
bool loaded();
uint32_t lemma_count();
PackMeta meta();

// One-shot lookups that do not disturb the currently open primary pack.
bool exact_at_path(const std::string& path, const std::string& lemma, Entry& out);
std::vector<std::string> prefix_at_path(const std::string& path, const std::string& query, int limit);

// Map folded translation gloss → display lemma (first wins). For reverse L2 lookup.
std::unordered_map<std::string, std::string> translation_index_at_path(const std::string& path);

bool exact(const std::string& lemma, Entry& out);
std::vector<std::string> prefix(const std::string& query, int limit);
std::vector<std::string> suggest(const std::string& query, int limit);

// Lemmas with freq_rank <= max_rank (0 = no cap), optional POS filter, up to limit.
std::vector<std::string> lemmas_by_freq(uint32_t max_rank, char pos_or_0, int limit);

// Same as lemmas_by_freq, but reads a pack file without touching the open primary.
std::vector<std::string> lemmas_by_freq_at_path(const std::string& path, uint32_t max_rank,
                                                char pos_or_0, int limit);

} // namespace tools::dictionary::dct2
