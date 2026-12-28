#include "cbr2/capture.h"
extern "C" int LLVMFuzzerTestOneInput (const uint8_t* data, size_t size)
{
    const auto c = cbr2::parseCalibration (std::string ((const char*) data, size));
    std::vector<float> ir (512, 0.0f); ir[10] = 1.0f;
    (void) c; return 0;
}
