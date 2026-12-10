#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tools::dictionary_flashcards {

struct CardProgress {
    std::string lang;
    std::string tier;
    std::string lemma;
    int box{1};      // 1..3
    int due_day{0};  // days since epoch
    int direction{0};
    bool hand_added{false};
};

struct DeckSettings {
    std::string lang;
    std::string tier;
    int word_cap{5000}; // cards per session (also frequency-pool ceiling)
    int direction{0};   // 0 A→B, 1 B→A
    int pos_filter{0};  // 0 any
    int daily_new{10};  // legacy; session length uses word_cap
    int streak{0};
    int last_grade_day{0};
    int new_today{0};
    int new_day{0};
};

DeckSettings load_settings();
void save_settings(const DeckSettings& s);

std::vector<CardProgress> load_cards();
void save_cards(const std::vector<CardProgress>& cards);

// Upsert a lemma into the active pack's deck, due today.
bool add_lemma_to_deck(const std::string& lemma);

int today_day(); // days since unix epoch (UTC)

} // namespace tools::dictionary_flashcards
