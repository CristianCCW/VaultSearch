#include "helpers.hpp"
#include "personal.hpp"
#include <fstream>

TEST_SUITE_BEGIN("personal");
TEST_CASE("personal source verification reads the original bytes, not the indexed text") {
    TempDir tmp;
    PersonalLibrary library{fs::canonical(tmp.path)};
    auto file = tmp.path/"news.txt";
    const std::string original = "\xef\xbb\xbf" "Blue café four\r\n";
    std::ofstream(file,std::ios::binary) << original;
    Document d;
    d.id = "news.txt";
    d.source = nlohmann::json{{"schema",1},{"relative",d.id},{"digest",toHex(blake2b(original))},{"indexed",utcNow()}}.dump();
    CHECK(library.verify(d).at("state") == "matched");
    CHECK(library.verify(d).at("original") == "Blue café four\r\n");
    std::ofstream(file,std::ios::binary) << "\xef\xbb\xbf" "Blue café five\r\n";
    CHECK(library.verify(d).at("state") == "changed");
    fs::rename(file,tmp.path/"moved.txt");
    CHECK(library.verify(d).at("state") == "missing");
    d.id = "../other.txt";
    d.source = nlohmann::json{{"schema",1},{"relative",d.id},{"digest","x"}}.dump();
    CHECK(library.verify(d).at("state") == "invalid path");
    d.source = "file import";
    CHECK_THROWS_AS(PersonalLibrary::record(d),Error);
}
TEST_CASE("personal import keeps failed updates out of the stored index") {
    TempDir tmp;
    ThreadPool pool(2);
    auto dir = tmp.path/"fiction";
    fs::create_directory(dir);
    auto m = model();
    Vault::create(tmp.path/"vault", kPass, m->digest(),m->dim(),kFastKdf);
    Vault v(tmp.path/"vault", kPass);
    PersonalLibrary library{fs::canonical(dir)};
    auto manage = [&](std::string action, std::string id="") {return library.manage(v,*m,pool,action,id);};
    std::ofstream(dir/"a.txt") << "Copper lighthouse.";
    std::ofstream(dir/"empty.txt");
    std::ofstream(dir/"other.pdf") << "fictional unsupported file";
    auto result = manage("import");
    CHECK(result["items"].size() == 1);
    CHECK(result["report"].size() == 3);
    CHECK(manage("reindex","a.txt")["report"][0]["status"] == "unchanged");
    std::ofstream(dir/"a.txt",std::ios::binary).put(static_cast<char>(0xff));
    CHECK(manage("reindex","a.txt")["report"][0]["status"] == "failed");
    CHECK(manage("verify","a.txt")["state"] == "changed");
    CHECK(v.loadIndex(pool)->extract("a.txt")->doc.text == "Copper lighthouse.");
    CHECK_THROWS_AS(manage("verify","../a.txt"), Error);
    CHECK(manage("remove","a.txt")["items"].empty());
    CHECK(fs::exists(dir/"a.txt"));
}
TEST_SUITE_END();
