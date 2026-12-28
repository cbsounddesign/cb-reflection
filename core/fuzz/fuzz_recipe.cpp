// Recipes come from other people: any byte sequence must either be rejected or give a state that builds.
#include "cbr2/project.h"
extern "C" int LLVMFuzzerTestOneInput (const uint8_t* data, size_t size)
{
    const std::string text ((const char*) data, size);
    cbr2::ProjectState s;
    if (cbr2::projectFromRecipe (text, s)) { const auto again = cbr2::projectToRecipe (s); cbr2::ProjectState t; if (! cbr2::projectFromRecipe (again, t)) __builtin_trap(); }
    cbr2::ProjectState l; cbr2::importLegacyRecipe (text, l);
    return 0;
}
