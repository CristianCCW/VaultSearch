#include "audit.hpp"

#include <fstream>

#include "json.hpp"
#include "serialize.hpp"

namespace fs = std::filesystem;

namespace vs {
namespace {
constexpr size_t kMaxRecord = 1 << 20;

[[noreturn]] void tampered(uint64_t record, const char* what) {
    throw Error("audit log verification failed at record " + std::to_string(record) + ": " + what);
}
}  // namespace

AuditLog::AuditLog(const fs::path& dir, const SecretKey& master)
    : log_(dir / "audit.log"),
      head_(dir / "audit.head"),
      lock_(dir / "audit.lock"),
      key_(master.derive("audit-record-v1")),
      headKey_(master.derive("audit-head-v1")) {}

void AuditLog::initialize() {
    if (fs::exists(head_) || fs::exists(log_)) throw Error("an audit log already exists");
    writeHead({});
}

std::string AuditLog::context(const Position& p) const {
    return "audit:" + std::to_string(p.records) + ":" + toHex(p.tag);
}

std::optional<AuditLog::Position> AuditLog::readHead() const {
    if (!fs::exists(head_)) return std::nullopt;
    Bytes plain = unseal(headKey_, "head", readFile(head_));
    ByteReader r(plain);
    Position p;
    p.records = r.get<uint64_t>();
    p.bytes = r.get<uint64_t>();
    p.tag = r.array<uint8_t>();
    return p;
}

void AuditLog::writeHead(const Position& p) const {
    ByteWriter w;
    w.put(p.records);
    w.put(p.bytes);
    w.array(p.tag);
    writeFileAtomic(head_, seal(headKey_, "head", w.take()));
}

AuditLog::Position AuditLog::scan(Position p, const std::function<void(const std::string&)>& visit, bool repairTail) {
    const auto head = readHead();
    const uint64_t size = fs::exists(log_) ? fs::file_size(log_) : 0;
    if (!head) tampered(p.records, "the head file is missing");
    if (size < p.bytes) tampered(p.records, "the log is shorter than before");
    bool headSeen = head->records == p.records && head->tag == p.tag;

    std::ifstream f(log_, std::ios::binary);
    f.seekg(static_cast<std::streamoff>(p.bytes));
    while (p.bytes < size) {
        uint32_t n = 0;
        uint64_t left = size - p.bytes;
        bool complete = left >= 4 && f.read(reinterpret_cast<char*>(&n), 4);
        if (complete && (n < kSealOverhead || n > kMaxRecord)) tampered(p.records, "malformed record");
        if (!complete || left - 4 < n) {
            // Power was lost mid-write. The record was never acknowledged, so it is safe to drop,
            // but only if everything the head vouches for is present.
            if (repairTail && headSeen) {
                f.close();
                fs::resize_file(log_, p.bytes);
                break;
            }
            tampered(p.records, "incomplete record at the end");
        }
        Bytes sealed(n);
        f.read(reinterpret_cast<char*>(sealed.data()), n);
        if (!f) tampered(p.records, "unreadable record");
        Bytes plain;
        try {
            plain = unseal(key_, context(p), sealed);
        } catch (const Error&) {
            tampered(p.records, "record was modified, moved or removed");
        }
        const std::string text(plain.begin(), plain.end());
        track(p, text);
        if (visit) visit(text);
        p.records += 1;
        p.bytes += 4 + n;
        p.tag.assign(sealed.begin() + 24, sealed.begin() + 40);
        if (head->records == p.records) {
            if (head->tag != p.tag) tampered(p.records, "the head does not match");
            headSeen = true;
        }
    }
    if (!headSeen) tampered(p.records, "records are missing from the end");
    return p;
}

void AuditLog::append(const std::string& actor, const std::string& action, const std::string& detailJson) {
    std::lock_guard lk(m_);
    FileLock fl(lock_);
    at_ = scan(at_, {}, true);  // picks up records that other processes added
    nlohmann::ordered_json rec;
    rec["time"] = utcNow();
    rec["actor"] = actor;
    rec["action"] = action;
    rec["detail"] = nlohmann::ordered_json::parse(detailJson);
    std::string text = rec.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
    Bytes sealed = seal(key_, context(at_), std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
    if (sealed.size() > kMaxRecord) throw Error("audit record too large");
    ByteWriter w;
    w.put(static_cast<uint32_t>(sealed.size()));
    Bytes frame = w.take();
    frame.insert(frame.end(), sealed.begin(), sealed.end());
    appendFileDurable(log_, frame);
    Position next = at_;
    next.records += 1;
    next.bytes += frame.size();
    next.tag.assign(sealed.begin() + 24, sealed.begin() + 40);
    writeHead(next);
    track(next, text);
    at_ = std::move(next);
}

void AuditLog::track(Position& p, const std::string& record) {
    auto j = nlohmann::json::parse(record);
    const std::string action = j.at("action");
    if (j.at("actor") != "system" || (action != "file.saving" && action != "file.saved")) return;
    FileVersion& v = p.files[j.at("detail").at("file")];
    const std::string version = j.at("detail").at("version");
    if (action == "file.saving") v.pending = version;
    else v = {version, ""};
}

void AuditLog::beginSave(const std::string& file, const std::string& version) {
    append("system", "file.saving", nlohmann::json{{"file", file}, {"version", version}}.dump());
}
void AuditLog::finishSave(const std::string& file, const std::string& version) {
    append("system", "file.saved", nlohmann::json{{"file", file}, {"version", version}}.dump());
}
AuditLog::FileVersion AuditLog::fileVersion(const std::string& file) {
    std::lock_guard lk(m_);
    FileLock fl(lock_);
    at_ = scan(at_, {}, false);
    auto it = at_.files.find(file);
    return it == at_.files.end() ? FileVersion{} : it->second;
}

AuditLog::Status AuditLog::verify(const std::function<void(const std::string&)>& visit) {
    std::lock_guard lk(m_);
    FileLock fl(lock_);
    Position p = scan({}, visit, false);
    return {p.records, toHex(p.tag)};
}

}  // namespace vs
