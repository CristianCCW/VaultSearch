#pragma once
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <random>
#include <tuple>

#include "app.hpp"
#include "doctest.h"
#include "json.hpp"

namespace vst {
using namespace vs;
namespace fs = std::filesystem;

inline const fs::path kRoot = VS_SOURCE_DIR;
inline constexpr KdfParams kFastKdf{64, 1};  // tests do not need slow hashing
inline constexpr const char* kPass = "correct horse battery staple";

inline std::shared_ptr<const Embedder> model() {
    static auto m = std::make_shared<const Embedder>(kRoot / "models");
    return m;
}

struct TempDir {
    fs::path path;
    TempDir() {
        uint8_t r[8];
        randomBytes(r);
        path = fs::temp_directory_path() / ("vaultsearch-test-" + toHex(r));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// The fictional records plus a slice of the NIST corpus, embedded once per run.
inline const std::vector<EmbeddedDocument>& corpus() {
    static const std::vector<EmbeddedDocument> docs = [] {
        auto d = loadJsonl(kRoot / "data/internal/internal.jsonl");
        auto nist = loadJsonl(kRoot / "data/nist/nist.jsonl");
        for (size_t i = 0; i < nist.size(); i += 60) d.push_back(nist[i]);
        ThreadPool pool(std::max(1u, std::thread::hardware_concurrency()));
        static const VectorCache cache = VectorCache::load(kRoot / "data/demo.vectors", *model());
        return embedAll(std::move(d), *model(), pool, {}, &cache);
    }();
    return docs;
}

inline Policy demoPolicy() {
    Policy p(kFastKdf);
    addDemoPolicy(p);
    return p;
}

inline void checkSameHits(const std::vector<Hit>& a, const std::vector<Hit>& b) {
    REQUIRE(a.size() == b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].id == b[i].id);
        CHECK(a[i].title == b[i].title);
        CHECK(a[i].snippet == b[i].snippet);
        // Bit-for-bit: even a rounding difference would be an observable signal.
        CHECK(std::tie(a[i].score, a[i].keyword, a[i].coverage, a[i].semantic) ==
              std::tie(b[i].score, b[i].keyword, b[i].coverage, b[i].semantic));
    }
}
}  // namespace vst
using namespace vst;
