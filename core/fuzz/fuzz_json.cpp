// libFuzzer target: parseJson + dump + re-parse must be stable and never crash.
#include "cbr2/json.h"

#include <cstdint>
#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput (const uint8_t* data, size_t size)
{
    using namespace cbr2;
    Json j;
    std::string err;
    JsonLimits lim;
    lim.maxNodes = 1u << 16;
    if (! parseJson (std::string_view ((const char*) data, size), j, &err, lim))
    {
        if (err.empty() || ! j.isNull()) std::abort();
        return 0;
    }
    for (int indent : { 0, 2 })
    {
        const std::string d1 = j.dump (indent);
        Json k;
        if (! parseJson (d1, k, &err)) std::abort();
        if (k.dump (indent) != d1) std::abort();
    }
    (void) j.number ("a", 0.0, -1.0, 1.0);
    (void) j[0]["x"].asInt();
    return 0;
}
