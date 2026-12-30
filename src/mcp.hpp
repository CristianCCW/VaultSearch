// Search for AI assistants: the Model Context Protocol (modelcontextprotocol.io), on behalf of one person at a time.
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "engine.hpp"
#include "json.hpp"

namespace vs {

class Mcp {
public:
    struct Caller {
        AccessContext who;
        std::shared_ptr<const SearchEngine> engine;
    };
    // Asked before every use of a tool, so that changed rights and documents count at once. Throws if the rights ended.
    using Open = std::function<Caller()>;
    using Log = std::function<void(const AccessContext& who, const char* action, const nlohmann::json& detail)>;

    // Over HTTP, newer clients repeat parts of the message in headers, and the two must agree.
    struct Headers {
        std::string version, method, name;
    };
    struct Answer {
        std::string message;  // empty: nothing to say, as for a notification
        int status = 200;     // for HTTP
    };
    Answer answer(std::string_view message, const Open& open, const Log& log, const Headers* headers = nullptr);

    static constexpr size_t kPerMinute = 120;  // uses of tools, for each person

private:
    bool tooMany(const std::string& user);
    nlohmann::json call(const std::string& tool, const nlohmann::json& arguments, const Open& open, const Log& log);

    std::mutex m_;
    std::map<std::string, std::pair<int64_t, size_t>> used_;  // the current minute of each person, and uses in it
};

}  // namespace vs
