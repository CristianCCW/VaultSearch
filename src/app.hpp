// Operations shared by the command line, the server and the tests.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "engine.hpp"
#include "vault.hpp"

namespace vs {

// One JSON object per line: id, title, text, classification, roles, and optionally source,
// summary and deny_roles. Unknown keys and missing access fields are errors, never guesses.
std::vector<Document> loadJsonl(const std::filesystem::path& file);
std::vector<Document> loadTextDirectory(const std::filesystem::path& dir, const Acl& acl);

using Progress = std::function<void(size_t done, size_t total)>;

struct IngestResult {
    size_t added = 0, updated = 0, unchanged = 0, embedded = 0;
};
// Adds or replaces documents by id. Vectors are reused when title and text did not change.
IngestResult ingest(Vault& vault, const Embedder& model, ThreadPool& pool, std::vector<Document> docs,
                    const Progress& progress = {}, const VectorCache* cache = nullptr);
std::vector<EmbeddedDocument> embedAll(std::vector<Document> docs, const Embedder& model, ThreadPool& pool,
                                       const Progress& progress = {}, const VectorCache* cache = nullptr);

struct DemoUser {
    const char *name, *display, *title;
    Level clearance;
    std::vector<std::string> roles;
};
const std::vector<DemoUser>& demoUsers();
inline constexpr const char* kDemoPassword = "demo-password-only";
inline constexpr const char* kDemoPassphrase = "demo-vault-not-for-real-data";
void addDemoPolicy(Policy& policy);

struct ServerOptions {
    int port = 8080;  // 0 picks a free port
    bool anyPortIfBusy = false;
    bool demo = false;
    bool secureCookie = false;              // set when a TLS reverse proxy is in front
    std::vector<std::string> allowedHosts;  // extra Host header values accepted (proxy setups)
    std::function<void(int port)> onReady;
    std::function<void(std::function<void()> stop)> onStopper;  // hands out a way to stop the server
};
// Serves the web interface on the loopback interface only. Blocks until stopped.
void serve(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt);

int runEval(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const std::filesystem::path& queries,
            bool sweep);
int runBench(const std::shared_ptr<const Embedder>& model, size_t maxDocs, const std::filesystem::path& jsonOut);

}  // namespace vs
