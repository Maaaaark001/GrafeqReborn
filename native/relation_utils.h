#pragma once

#include <string>

namespace gu {

std::string normalizeRelationInput(const std::string &input);
/* Decode the text of a relation field stored in a classic graph file:
   stop at the first NUL, then apply normalizeRelationInput() so the glyph
   substitutions (multiplication sign, degree, sqrt ...) become parser text. */
std::string decodeGrafEqText(const std::string &raw);
/* -1 = no axis-variable clue, 0 = Cartesian variables used, 1 = polar only. */
int relationPolarPreference(const std::string &input);

bool validateRelation(const std::string &input,
                      std::string *normalized = nullptr,
                      std::string *error = nullptr,
                      std::string *type = nullptr);

} // namespace gu
