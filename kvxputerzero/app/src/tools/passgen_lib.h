#pragma once

#include <string>
#include <vector>

namespace tools::passgen {

struct Options {
    int length = 16;
    int count = 1;
    bool digits = true;
    bool lower = true;
    bool upper = true;
    bool symbols = false;
    bool avoid_ambiguous = false;  // drop look-alike chars (0/O, 1/l/I, |…)
};

std::string build_alphabet(const Options& opt);
std::vector<std::string> generate(const Options& opt);

// Shannon entropy estimate in bits for one password with these options
// (length * log2(alphabet size)). 0 when no character class is enabled.
double entropy_bits(const Options& opt);
// Short qualitative label for an entropy value ("weak"/"fair"/"strong"/"very strong").
const char* strength_label(double bits);
bool append_to_file(const std::vector<std::string>& passwords, std::string& path_out, std::string& error);

} // namespace tools::passgen
