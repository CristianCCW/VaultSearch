// libFuzzer entry: cmake -DVS_FUZZ=ON -DVS_SANITIZE=address,undefined with Clang.
#include "index.hpp"
#include "text.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace vs;
    if (size == 0) return 0;
    std::span<const uint8_t> in(data + 1, size - 1);
    std::string_view s(reinterpret_cast<const char*>(in.data()), in.size());
    try {
        switch (data[0] % 3) {
            case 0: (void)Policy::deserialize(in); break;
            case 1: {
                static ThreadPool pool(1);
                (void)Index::deserialize(in, pool);
                break;
            }
            default:
                for (auto& t : analyze(s))
                    if (t.begin >= t.end || t.end > s.size()) __builtin_trap();
        }
    } catch (const Error&) {
    }
    return 0;
}
