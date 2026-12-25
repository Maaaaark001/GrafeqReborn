#pragma once

#include <string>

namespace gu {

std::string normalizeRelationInput(const std::string &input);
/* -1 = no axis-variable clue, 0 = Cartesian variables used, 1 = polar only. */
int relationPolarPreference(const std::string &input);

bool validateRelation(const std::string &input,
                      std::string *normalized = nullptr,
                      std::string *error = nullptr,
                      std::string *type = nullptr);

} // namespace gu
