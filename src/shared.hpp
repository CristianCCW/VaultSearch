// The usual design, only to compare with: one index of everything, whose results are filtered afterwards.
#pragma once
#include <map>

#include "engine.hpp"

namespace vs {

// Never used to answer a real question. The demo and `vaultsearch leaks` show with it what
// hidden documents change when access is checked after ranking.
class SharedIndex {
public:
    SharedIndex(std::shared_ptr<const Embedder> model, const Index& stored, ThreadPool& pool);
    std::vector<Hit> search(const AccessContext& who, std::string_view query, const SearchOptions& opt = {}) const;

private:
    std::map<std::string, Acl> rules_;  // before engine_, which is built from what this one takes out
    AccessContext anyone_;
    SearchEngine engine_;
};

}  // namespace vs
