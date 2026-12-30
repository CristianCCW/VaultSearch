// The demo inside a web page, compiled to WebAssembly by tools/browser_demo.py. It is the usual server and search. Requests come
// from the page instead of a network, and the vault lies in the page's memory. The page puts `data` and `models` there first.
#include <emscripten/emscripten.h>

#include <cstdlib>

#include "app.hpp"
#include "platform.hpp"

namespace {
struct Demo {
    vs::ThreadPool pool{1};
    std::shared_ptr<const vs::Embedder> model = std::make_shared<const vs::Embedder>("/models");
    vs::Vault vault;
    vs::LocalServer server;
    static vs::ServerOptions options() {
        vs::ServerOptions opt;
        opt.demo = true;
        return opt;
    }
    // Slow password hashing protects nothing here: the password is on the page and the vault is gone when the page closes.
    static const char* made(const vs::Embedder& model, vs::ThreadPool& pool) {
        vs::createDemoVault("/vault", "/data", model, pool, {}, {1024, 1});
        return "/vault";
    }
    Demo() : vault(made(*model, pool), vs::kDemoPassphrase), server(vault, model, pool, options()) {}
};
Demo* demo = nullptr;
std::string last;
}  // namespace

extern "C" {
// Both return text that stays valid until the next call. `vs_start` returns an error, or nothing.
EMSCRIPTEN_KEEPALIVE const char* vs_start() {
    last.clear();
    try {
        setenv("VAULTSEARCH_STATE_DIR", "/state", 1);
        demo = new Demo;
    } catch (const std::exception& e) {
        last = e.what();
    }
    return last.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* vs_answer(const char* request) {
    last = demo->server.answer(request);
    return last.c_str();
}
}
