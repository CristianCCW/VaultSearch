// Encrypted, append-only, chained audit trail.
//
// Each record is sealed with its position and the previous record's tag as authenticated
// context, so editing, reordering, inserting or deleting records breaks verification. A
// separate sealed counter detects a cut-off tail.
#pragma once
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#include "crypto.hpp"

namespace vs {

class AuditLog {
public:
    AuditLog(const std::filesystem::path& dir, const SecretKey& masterKey);

    void initialize();  // once, for a new vault; afterwards a missing log counts as tampering

    // Returns only once the record is on disk. If that fails it throws, and callers must not
    // release the information the record describes.
    void append(const std::string& actor, const std::string& action, const std::string& detailJson = "{}");

    struct Status {
        uint64_t records = 0;
        std::string head;  // tag of the newest record; note it elsewhere to detect a full rollback
    };
    // Checks the whole chain, passing each record (JSON) to `visit`. Throws if anything is wrong.
    Status verify(const std::function<void(const std::string&)>& visit = {});

private:
    struct Position {
        uint64_t records = 0, bytes = 0;
        Bytes tag = Bytes(16);
    };
    std::string context(const Position& p) const;
    Position scan(Position from, const std::function<void(const std::string&)>& visit, bool repairTail);
    std::optional<Position> readHead() const;
    void writeHead(const Position& p) const;

    std::filesystem::path log_, head_, lock_;
    SecretKey key_, headKey_;
    std::mutex m_;
    Position at_;
};

}  // namespace vs
