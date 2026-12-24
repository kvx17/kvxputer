#include "i18n.h"

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>

namespace {

// GNU .mo file: two sorted tables of {length, offset} into the same buffer.
class Catalog {
public:
    static std::unique_ptr<Catalog> open(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return nullptr;
        std::unique_ptr<Catalog> c(new Catalog);
        c->data_.assign(std::istreambuf_iterator<char>(in), {});
        if (c->data_.size() < 28 || c->u32(0) != 0x950412deu) return nullptr;
        c->count_ = c->u32(8);
        c->ids_ = c->u32(12);
        c->texts_ = c->u32(16);
        if (!c->table_ok(c->ids_) || !c->table_ok(c->texts_)) return nullptr;
        const char* header = c->find("");
        c->zero_is_one_ = header && std::strstr(header, "plural=(n > 1)"); // Hindi, French, Portuguese
        c->by_last_digit_ = header && std::strstr(header, "n%10"); // Polish, unlike Czech and Slovak
        return c;
    }

    // `length` receives the full length: plural forms sit back to back, NUL separated.
    const char* find(const char* id, size_t* length = nullptr) const {
        uint32_t lo = 0;
        uint32_t hi = count_;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const int order = std::strcmp(id, string_at(ids_, mid));
            if (order == 0) {
                const char* text = string_at(texts_, mid);
                if (length) *length = u32(texts_ + size_t{mid} * 8);
                return *text ? text : nullptr;
            }
            if (order < 0) hi = mid;
            else lo = mid + 1;
        }
        return nullptr;
    }

    bool zero_is_one() const { return zero_is_one_; }
    bool by_last_digit() const { return by_last_digit_; }

private:
    uint32_t u32(size_t at) const {
        uint32_t v = 0;
        std::memcpy(&v, data_.data() + at, sizeof(v)); // both targets are little-endian, like the files
        return v;
    }

    const char* string_at(uint32_t table, uint32_t i) const {
        return data_.data() + u32(table + size_t{i} * 8 + 4);
    }

    bool table_ok(uint32_t table) const {
        const uint64_t size = data_.size();
        if (uint64_t{table} + uint64_t{count_} * 8 > size) return false;
        for (uint32_t i = 0; i < count_; ++i) {
            const uint64_t end = uint64_t{u32(table + size_t{i} * 8)} + u32(table + size_t{i} * 8 + 4);
            if (end >= size || data_[end] != '\0') return false;
        }
        return true;
    }

    std::string data_;
    uint32_t count_ = 0;
    uint32_t ids_ = 0;
    uint32_t texts_ = 0;
    bool zero_is_one_ = false;
    bool by_last_digit_ = false;
};

std::atomic<const Catalog*> active{nullptr};
std::atomic<bool> active_rtl{false};

// Which form to use, chosen by how many the catalog has.
// Chinese and Japanese have 1; Polish, Czech and Slovak 3; Arabic 6; all others 2.
size_t plural_index(size_t forms, unsigned long n, bool zero_is_one, bool by_last_digit) {
    if (forms == 6) {
        if (n <= 2) return n;
        const unsigned long rest = n % 100;
        return rest >= 3 && rest <= 10 ? 3 : rest >= 11 ? 4 : 5;
    }
    if (forms == 3) {
        const unsigned long ten = by_last_digit ? n % 10 : n, hundred = n % 100;
        return n == 1 ? 0 : ten >= 2 && ten <= 4 && (hundred < 12 || hundred > 14) ? 1 : 2;
    }
    return forms > 1 && n != 1 && !(n == 0 && zero_is_one) ? 1 : 0;
}

const char* lookup(const char* id, size_t* length = nullptr) {
    const Catalog* c = active.load(std::memory_order_acquire);
    return c && id && *id ? c->find(id, length) : nullptr;
}

} // namespace

const char* tr(const char* text) {
    const char* found = *text ? lookup(text) : nullptr; // the empty key is the header of the .mo file
    return found ? found : text;
}

const char* trc(const char* context, const char* text) {
    const char* found = lookup((std::string(context) + '\004' + text).c_str());
    return found ? found : text;
}

const char* trn(const char* one, const char* many, unsigned long n) {
    size_t length = 0;
    const Catalog* c = active.load(std::memory_order_acquire);
    const char* found = c ? c->find(one, &length) : nullptr;
    if (!found) return n != 1 ? many : one;
    size_t forms = 1;
    for (size_t i = 0; i < length; ++i) forms += found[i] == '\0';
    for (size_t i = plural_index(forms, n, c->zero_is_one(), c->by_last_digit()); i > 0; --i) found += std::strlen(found) + 1;
    return found;
}

static const std::string kLrm = "\u200E"; // invisible left-to-right mark

std::string sfmt(const char* format, ...) {
    va_list args;
    va_start(args, format);
    va_list again;
    va_copy(again, args);
    char buf[512];
    const int n = std::vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    std::string out;
    if (n > 0 && static_cast<size_t>(n) < sizeof(buf)) {
        out.assign(buf, static_cast<size_t>(n));
    } else if (n > 0) {
        out.resize(static_cast<size_t>(n));
        std::vsnprintf(out.data(), out.size() + 1, format, again);
    }
    va_end(again);
    if (active_rtl) {
        // The catalog wraps each placeholder in left-to-right marks. Around an Arabic value they would move the spaces.
        const auto arabic = [&out](size_t lead) {
            const auto c = static_cast<unsigned char>(out[lead]);
            return (c == 0xD8 && static_cast<unsigned char>(out[lead + 1]) >= 0xA0) || (c >= 0xD9 && c <= 0xDB);
        };
        for (size_t at = 0; (at = out.find(kLrm, at)) != std::string::npos;) {
            const size_t next = at + kLrm.size();
            const size_t open = at && out[at - 1] == ')' ? out.rfind('(', at) : std::string::npos;
            if ((next + 1 < out.size() && arabic(next)) || (at >= 2 && arabic(at - 2))) out.erase(at, kLrm.size());
            // An Arabic value that ends in "(...)": an Arabic mark keeps the last bracket on its side.
            else if (open != std::string::npos && open >= 3 && arabic(open - 3)) out.replace(at, kLrm.size(), "\u061C");
            else at = next;
        }
    }
    return out;
}

namespace i18n {

bool is_supported(const std::string& code) {
    for (const auto& l : kLanguages) {
        if (code == l.code) return true;
    }
    return false;
}

bool load(const std::string& mo_path) {
    // Never freed: a worker thread or a label may still hold a pointer into an earlier catalog.
    static std::map<std::string, std::unique_ptr<Catalog>> loaded;
    active_rtl = false;
    if (mo_path.empty()) {
        active.store(nullptr, std::memory_order_release);
        return true;
    }
    auto& slot = loaded[mo_path];
    if (!slot) slot = Catalog::open(mo_path);
    active.store(slot.get(), std::memory_order_release);
    for (const auto& l : kLanguages) {
        if (slot && l.rtl && mo_path.ends_with(std::string("/") + l.code + ".mo")) active_rtl = true;
    }
    return slot != nullptr;
}

bool is_rtl() {
    return active_rtl;
}

std::string ltr(const std::string& text) {
    return active_rtl ? kLrm + text + kLrm : text;
}

bool has_rtl_letters(const std::string& text) {
    for (const unsigned char c : text) {
        if (c >= 0xD8 && c <= 0xDB) return true; // first byte of U+0600-U+06FF, never a later byte
    }
    return false;
}

std::string join(const std::string& a, const char* separator, const std::string& b) {
    const char* mark = is_rtl() ? "\u061C" : ""; // LVGL takes "—", "·" and "•" for left-to-right letters
    return a + mark + separator + mark + b;
}

std::string clip(const std::string& text, size_t max_chars) {
    size_t i = 0;
    for (size_t chars = 0; i < text.size(); ++i) {
        const bool starts_char = (static_cast<unsigned char>(text[i]) & 0xC0) != 0x80;
        if (starts_char && chars++ == max_chars) break;
    }
    return text.substr(0, i);
}

bool is_question(const std::string& text) {
    for (const char* mark : {"?", "\uFF1F", "\u061F"}) { // ASCII, Chinese, Arabic/Persian
        const size_t n = std::strlen(mark);
        if (text.size() >= n && text.compare(text.size() - n, n, mark) == 0) return true;
    }
    return false;
}

} // namespace i18n
