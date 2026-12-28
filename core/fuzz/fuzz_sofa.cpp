#include "cbr2/hrtf.h"
extern "C" int LLVMFuzzerTestOneInput (const uint8_t* data, size_t size)
{
    cbr2::HrtfSet set; cbr2::loadSofa (data, size, set);
    return 0;
}
