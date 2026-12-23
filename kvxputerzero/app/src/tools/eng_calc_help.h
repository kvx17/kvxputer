#pragma once

#include "eng_calc_lib.h"

#include <string>

namespace tools::engcalc {

// Multi-line help for the calculator modal (what / fields / example / keys), in the active language.
std::string help_text(Op op);

// Life-counter scoring help (game 0=Yu-Gi-Oh, 1=Magic, 2=Truco).
const char* life_help_text(int game);

std::string scientific_help_text();

} // namespace tools::engcalc
