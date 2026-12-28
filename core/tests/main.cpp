#include "test.h"
#include <cstring>
int main (int argc, char** argv)
{
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int run = 0;
    for (auto& c : cbrtest::cases())
    {
        if (filter && ! std::strstr (c.name, filter)) continue;
        const int before = cbrtest::failures();
        std::printf ("[ RUN ] %s\n", c.name); std::fflush (stdout);
        c.fn(); ++run;
        std::printf ("%s %s\n", cbrtest::failures() == before ? "[  OK ]" : "[FAIL ]", c.name);
    }
    std::printf ("%d tests, %d failures\n", run, cbrtest::failures());
    return cbrtest::failures() == 0 ? 0 : 1;
}
