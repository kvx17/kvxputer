#pragma once

#include <string>
#include <unordered_set>
#include <vector>

namespace tools::dictionary_word_lists {

constexpr const char* kIgnore = "ignore";
constexpr const char* kLearned = "learned";
constexpr const char* kWant = "want";
constexpr const char* kFavorites = "favorites";

struct WordRef {
    std::string lang;  // language code, e.g. es
    std::string lemma;
};

struct WordList {
    std::string id;
    std::string name;
    bool builtin{false};
    std::vector<WordRef> words;
};

std::vector<WordList> load_all();
void save_all(const std::vector<WordList>& lists);

// Ensure builtin lists exist (ignore / learned / want / favorites).
void ensure_builtins();

WordList* find_mut(std::vector<WordList>& lists, const std::string& id);
const WordList* find(const std::vector<WordList>& lists, const std::string& id);

bool contains(const std::string& list_id, const std::string& lang, const std::string& lemma);
bool add_word(const std::string& list_id, const std::string& lang, const std::string& lemma);
bool remove_word(const std::string& list_id, const std::string& lang, const std::string& lemma);

// Create a custom list; returns id (empty on failure).
std::string create_list(const std::string& name);
bool delete_list(const std::string& id); // rejects builtins

// Lemmas skipped in random decks: Don't show again (+ Learned).
std::unordered_set<std::string> blocked_keys(const std::string& lang);
// Only the Don't show again list.
std::unordered_set<std::string> ignore_keys(const std::string& lang);

std::string key(const std::string& lang, const std::string& lemma);

} // namespace tools::dictionary_word_lists
