// Operations shared by the command line, the server and the tests.
#pragma once
#include <chrono>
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

// Reads a file or every readable file in a folder (see extract.hpp for the kinds). A file or folder
// that cannot be read does not stop the others; it is listed with the reason.
struct FolderImport {
    std::vector<Document> docs;
    std::vector<std::pair<std::string, std::string>> skipped;  // name, reason
    size_t otherKinds = 0;                                      // files of kinds that are not read
};
FolderImport loadFiles(const std::vector<std::filesystem::path>& paths, const Acl& acl);
FolderImport loadFiles(const std::filesystem::path& path, const Acl& acl);

using Progress = std::function<void(size_t done, size_t total)>;

struct IngestResult {
    size_t added = 0, updated = 0, unchanged = 0, embedded = 0;
    std::vector<std::string> conflicts;  // left alone, because someone else changed or removed them meanwhile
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
// A new vault with the documents and people of the demo, from the folder `data` of the repository.
IngestResult createDemoVault(const std::filesystem::path& vault, const std::filesystem::path& data, const Embedder& model, ThreadPool& pool,
                             const Progress& progress = {}, const KdfParams& kdf = {});

struct ServerOptions {
    std::filesystem::path personalRoot;
    std::filesystem::path personalVault;  // created or unlocked from the browser
    std::string launchDigest; // single-use code, local personal mode only
    std::chrono::milliseconds watchEvery{1000};
    std::chrono::seconds quitAfter{60 * 60};  // a locked personal library without requests ends the process
    int port = 8080;  // 0 picks a free port
    bool anyPortIfBusy = false;
    bool demo = false;
    std::chrono::seconds idleLimit{15 * 60}, sessionLimit{8 * 60 * 60};
    bool secureCookie = false;              // set when a TLS reverse proxy is in front
    std::vector<std::string> allowedHosts;  // extra Host header values accepted (proxy setups)
    std::function<void(int port)> onReady;
    std::function<void(std::function<void()> stop)> onStopper;  // hands out a way to stop the server
};
// Serves the web interface on the loopback interface only. Blocks until stopped.
void serve(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt);
// The same server without a network, for the demo that runs inside a web page.
class LocalServer {
public:
    LocalServer(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt);
    ~LocalServer();
    std::string answer(std::string request);  // a whole HTTP/1.1 request to localhost:<opt.port>, and the whole response
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
// Personal mode. `vault` may be empty: the browser page then asks for the passphrase.
void servePersonal(std::shared_ptr<Vault> vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt);

int runEval(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const std::filesystem::path& queries,
            bool sweep);
// Counts the answers that hidden documents influence, here and in a design that filters results.
int runLeakCheck(Vault& vault, const std::shared_ptr<const Embedder>& model, ThreadPool& pool,
                 const std::filesystem::path& queries);
// Quality on a downloaded public benchmark. Writes result lists in TREC format to `runs` if given,
// and returns 1 if nDCG@10 is below `atLeast`.
int runBeir(const std::shared_ptr<const Embedder>& model, ThreadPool& pool, const std::filesystem::path& dir,
            const std::filesystem::path& runs, double atLeast, const Progress& progress);
// How well answers are found in a text, and noticed to be missing, on SQuAD 2.0. Writes every answer to `out` if given.
int runSquad(const Embedder& model, ThreadPool& pool, const std::filesystem::path& file, const std::filesystem::path& out);
// What separate statistics cost, from 2 access rules to one for every document.
int runRulesBench(size_t documents, const std::filesystem::path& jsonOut);
// Whether the time an answer takes tells that hidden documents contain a word.
int runTimingBench(const std::filesystem::path& jsonOut);
int runBench(const std::shared_ptr<const Embedder>& model, size_t maxDocs, const std::filesystem::path& jsonOut);

}  // namespace vs
