// Encrypted, append-only, chained audit trail.
//
// Each record is sealed with its position and the previous record's tag as authenticated
// context, so editing, reordering, inserting or deleting records breaks verification. A
// separate sealed counter detects a cut-off tail. A second copy of that counter, the witness,
// is kept outside the vault directory. It reveals that the whole directory was replaced by an
// older copy, which is consistent in itself.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>

#include "crypto.hpp"

namespace vs {

class AuditLog {
public:
    AuditLog(const std::filesystem::path& dir, const SecretKey& masterKey, const std::filesystem::path& witnessDir = userStateDirectory());

    void initialize();  // once, for a new vault; afterwards a missing log counts as tampering

    // Returns only once the record is on disk. If that fails it throws, and callers must not
    // release the information the record describes.
    void append(const std::string& actor, const std::string& action, const std::string& detailJson = "{}");

    // Which version of a vault file is current. Saves are logged before and after they happen,
    // so while one is in progress (or was interrupted) two versions are acceptable.
    struct FileVersion {
        std::string committed, pending;
        bool accepts(const std::string& v) const { return !v.empty() && (v == committed || v == pending); }
    };
    void beginSave(const std::string& file, const std::string& version);
    void finishSave(const std::string& file, const std::string& version);
    FileVersion fileVersion(const std::string& file);

    // False if this computer has no witness for a vault that has been used before, so that an
    // older copy of the whole directory would go unnoticed this once.
    bool hasWitness() const;
    // Goes on from an older copy that was restored on purpose. The log records that it happened.
    void acceptRestore();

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
        std::map<std::string, FileVersion> files;
    };
    static void track(Position& p, const std::string& record);
    std::string context(const Position& p) const;
    Position scan(Position from, const std::function<void(const std::string&)>& visit, bool repairTail, bool checkWitness = true);
    std::optional<Position> readCounter(const std::filesystem::path& file) const;
    void writeCounter(const std::filesystem::path& file, const Position& p) const;

    std::filesystem::path log_, head_, lock_, witness_;
    SecretKey key_, headKey_;
    std::mutex m_;
    Position at_;
};

}  // namespace vs
