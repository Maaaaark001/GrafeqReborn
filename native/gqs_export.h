#pragma once

#include <string>
#include <vector>

#include "gqs_import.h"

/* Write a GrafEq `.gqs` skeleton file from the relation list plus the view
   bounds, relation colours and view background colour.  The output uses the
   same TLV layout the importer decodes, so a file saved here can be opened by
   GrafEq 2.13 and re-imported by this program.  The expression text is
   re-encoded to GrafEq's internal form (font markers, `\t` conjunct
   separators, `\x1b` end marker and the glyph substitutions the importer
   reverses).  Returns false and fills `error` on failure. */
bool exportGqsFile(const std::string &path,
                   const std::vector<GqsRelation> &relations,
                   const GqsView &view,
                   std::string *error = nullptr);
