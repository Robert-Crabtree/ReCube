// driver_test WANTED [works|proven|trouble|forget]...: what tests/driver.sh starts.
#include "../driver.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>

int main(int argc, char** argv) {
    driver::use(argv[1] == std::string("1"), argv);
    for (int i = 2; i < argc; ++i) {
        if (argv[i] == std::string("works")) driver::works();
        if (argv[i] == std::string("proven")) driver::proven();
        if (argv[i] == std::string("trouble")) driver::trouble();
        if (argv[i] == std::string("forget")) driver::forget();
    }
    const char *path = std::getenv("LD_LIBRARY_PATH"), *gbm = std::getenv("GBM_BACKENDS_PATH");
    std::printf("%s|%s\n", path ? path : "", gbm ? gbm : "");
}
