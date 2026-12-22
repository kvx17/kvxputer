#pragma once

#include "totp_lib.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tools::vault {

struct Note {
    std::string id;
    std::string title;
    std::string body;
};

bool is_unlocked();
bool notes_mode();
void set_notes_mode(bool on);
bool exists(); // true when vault.dat is already on disk

// Unlock with passphrase. Wrong passphrase fails without creating/truncating.
// When vault.dat is missing, use create() instead (first-time setup).
bool unlock(const std::string& passphrase, std::string& error);
// First-time: create vault.dat with this passphrase (rejects empty). Writes immediately.
bool create(const std::string& passphrase, std::string& error);
// While unlocked: re-key and rewrite vault.dat with a new passphrase.
bool change_passphrase(const std::string& new_passphrase, std::string& error);
void lock();

// Persist current in-memory vault to vault.dat (requires unlocked).
bool save(std::string& error);

bool import_done();
bool offer_import(); // true when unlocked, import not done, and plaintext files exist
bool import_plaintext_secrets(std::string& error); // copies passwords.txt / totp.json; does not delete
bool mark_import_done(std::string& error);

// Notes (in-memory; save() writes whole vault)
bool list_notes(std::vector<Note>& out, std::string& error);
bool read_note(const std::string& id, std::string& body, std::string& error);
bool save_note(std::string& id, const std::string& body, std::string& error);
bool delete_note(const std::string& id, std::string& error);

// Password generator / TOTP choke points when vault is unlocked.
bool append_passwords(const std::vector<std::string>& passwords, std::string& error);
bool load_totp(std::vector<tools::totp::Account>& accounts, std::string& error);
bool save_totp(const std::vector<tools::totp::Account>& accounts, std::string& error);

std::string storage_path();

} // namespace tools::vault
