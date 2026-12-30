#include "shared.hpp"

namespace vs {
namespace {

std::shared_ptr<const Index> merge(const Index& stored, std::map<std::string, Acl>& rules, ThreadPool& pool) {
    auto docs = stored.exportAll();
    for (auto& e : docs) {
        rules[e.doc.id] = e.doc.acl;
        e.doc.acl = {Level::Public, {"*"}, {}};
    }
    return Index::build(std::move(docs), stored.dim(), stored.modelDigest(), pool);
}

AccessContext reader() {
    Policy open(KdfParams{8, 1});
    open.addRole("reader");
    open.addUser("reader", "", "evaluation only", Level::Public, {"reader"});
    return open.actAs("reader");
}

}  // namespace

SharedIndex::SharedIndex(std::shared_ptr<const Embedder> model, const Index& stored, ThreadPool& pool)
    : anyone_(reader()), engine_(std::move(model), merge(stored, rules_, pool), pool) {}

std::vector<Hit> SharedIndex::search(const AccessContext& who, std::string_view query, const SearchOptions& opt) const {
    SearchOptions wide = opt;
    wide.limit = SearchOptions::kMaxLimit;
    std::vector<Hit> kept;
    for (Hit& h : engine_.search(anyone_, query, wide))
        if (kept.size() < opt.limit && who.canRead(rules_.at(h.id))) kept.push_back(std::move(h));
    return kept;
}

}  // namespace vs
