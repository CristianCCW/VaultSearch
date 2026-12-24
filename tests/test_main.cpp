#define DOCTEST_CONFIG_IMPLEMENT
#include "helpers.hpp"

int main(int argc, char** argv) {
    TempDir state;  // keeps the tests out of the user's real program state
#ifdef _WIN32
    _putenv_s("VAULTSEARCH_STATE_DIR", state.path.string().c_str());
#else
    setenv("VAULTSEARCH_STATE_DIR", state.path.c_str(), 1);
#endif
    return doctest::Context(argc, argv).run();
}
