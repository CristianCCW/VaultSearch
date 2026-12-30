// Reading PDF, Word and web pages, including damaged and hostile ones.
#include <fstream>

#include "extract.hpp"
#include "helpers.hpp"
#include "text.hpp"

TEST_SUITE_BEGIN("extract");

namespace {

Extracted fromFile(const char* name) {
    const fs::path p = kRoot / "tests/files" / name;
    return extract(readFile(p), p.extension().string());
}

std::span<const uint8_t> bytes(std::string_view s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

bool contains(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

// A PDF of one page with the given page description. Positions are not needed to read one.
std::string onePage(const std::string& content, const std::string& more = "") {
    return "%PDF-1.4\n1 0 obj <</Type/Catalog /Pages 2 0 R>> endobj\n"
           "2 0 obj <</Type/Pages /Kids[3 0 R] /Count 1>> endobj\n"
           "3 0 obj <</Type/Page /Parent 2 0 R /Contents 4 0 R /Resources <</Font <</F1 5 0 R>>>> >> endobj\n"
           "4 0 obj <</Length " + std::to_string(content.size()) + ">> stream\n" + content + "\nendstream endobj\n"
           "5 0 obj <</Type/Font /Subtype/Type1 /BaseFont/Helvetica /Encoding/WinAnsiEncoding>> endobj\n" + more +
           "trailer <</Root 1 0 R>>\n";
}

// The text of a PDF of one page, without the mark at its end.
std::string pdf(const std::string& data) {
    std::string text = extract(bytes(data), ".pdf").text;
    REQUIRE(text.ends_with('\f'));
    text.pop_back();
    return text;
}

}  // namespace

TEST_CASE("unpacks every kind of DEFLATE block") {
    const auto unpack = [](const char* hex) {
        const Bytes b = inflate(fromHex(hex), 1 << 20);
        return std::string(b.begin(), b.end());
    };
    CHECK(unpack("010600f9ff73746f726564") == "stored");
    CHECK(unpack("4bcbac484d5148ce4f492dd65148437000") == "fixed codes, fixed codes");
    const char* dynamic =
        "9dd2bb0980401444d1dc2a5e01228e7fcb5970456151d11758be185880379be44673d2ba452b6d9f2d98c7dbcd97e076c62306bff26f58d8a66f17597a1b81a6024d0d9a06342d683ad0f4a0194033924f1104224184828805110c221a443888781001a19f221e";
    std::string lines;
    for (int i = 0; i < 20; ++i) lines += "line " + std::to_string(i) + " of a text that repeats, repeats and repeats.\n";
    CHECK(unpack(dynamic) == lines);

    const Bytes whole = fromHex(dynamic);
    for (size_t n = 0; n < whole.size(); ++n) CHECK_THROWS_AS(inflate(std::span(whole).first(n), 1 << 20), Error);
    const Bytes part = inflate(std::span(whole).first(whole.size() - 5), 1 << 20, true);
    CHECK((part.size() > 100 && std::equal(part.begin(), part.end(), lines.begin())));
}

TEST_CASE("a small file cannot unpack to unlimited data") {
    const Bytes zeros = fromHex("edc13101000000c2a0f54f6d0d0fa0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000805703");
    CHECK(inflate(zeros, 100000).size() == 100000);
    CHECK_THROWS_AS(inflate(zeros, 99999), Error);
    CHECK_THROWS_AS(inflate(zeros, 99999, true), Error);
}

TEST_CASE("reads files made by Word, LibreOffice, Chromium and ReportLab") {
    for (const char* name : {"word.docx", "office.pdf", "browser.pdf", "page.html"}) {
        CAPTURE(name);
        const std::string text = fromFile(name).text;
        CHECK(text.starts_with("Travel policy\n"));
        CHECK(contains(text, "Employees may book first class only on flights longer than nine hours."));
        CHECK(contains(text, "The daily meal allowance is 58 euros."));
        CHECK(contains(text, "Hotel limit"));
        CHECK(contains(text, "140 euros"));
        CHECK_FALSE(contains(text, "never index this"));  // a script in the web page
    }
    CHECK(fromFile("boxes.docx").text == "Rule SC-13 applies.\nOnly once.");  // a box stored twice, and an unusual main part
    CHECK_FALSE(contains(fromFile("word.docx").text, "40 euros."));  // text deleted with "track changes"
    CHECK(fromFile("page.html").title == "Travel policy");
    // Lines are joined, and so is a word divided at the end of one.
    CHECK(fromFile("columns.pdf").text ==
          "Backups are encrypted and kept in two buildings. A restoration test takes place every quarter.\f");
}

TEST_CASE("the text of a PDF says where each page ends") {
    const auto text = [](const std::vector<std::string>& pages) { return extract(bytes(pdfOf(pages)), ".pdf").text; };
    CHECK(text({"One."}) == "One.\f");
    CHECK(text({"One.", "", "Three."}) == "One.\n\f\f\nThree.\f");
    CHECK(text({"", "Two.", ""}) == "\f\nTwo.\f\f");
    // A letter that claims to be a form feed is not the end of a page. Other formats have no pages.
    CHECK(pdf(onePage("BT /F1 10 Tf (a) Tj <01> Tj (b) Tj ET", "5 0 obj <</Type/Font /Subtype/Type1 /BaseFont/Helvetica /ToUnicode 6 0 R>> endobj\n"
                      "6 0 obj <</Length 40>> stream\n1 beginbfchar <01> <000C> endbfchar      \nendstream endobj\n")).find('\f') == std::string::npos);
    CHECK(extract(bytes("<p>one\ftwo</p>"), ".html").text.find('\f') == std::string::npos);

    const std::string three = "One.\n\f\f\nThree and more.\n\f\nFour.\f";
    const auto on = [&](std::string_view from, std::string_view to) {
        const Pages p = pagesOf(three, {static_cast<uint32_t>(three.find(from)), static_cast<uint32_t>(three.find(to) + to.size())});
        return std::pair{p.first, p.last};
    };
    CHECK(on("One.", "One.") == std::pair{1u, 1u});
    CHECK(on("Three", "more.") == std::pair{3u, 3u});
    CHECK(on("more.", "Four.") == std::pair{3u, 4u});
    CHECK(pagesOf("no pages here", {0, 5}).first == 0);
    CHECK(pagesOf(three, {0, 0}).first == 0);  // a summary
    for (const Passage& p : splitPassages(three, model()->tokenizer(), 160)) {
        CHECK(three[p.begin] != '\f');
        CHECK(three[p.end - 1] != '\f');
    }
}

TEST_CASE("reads the page descriptions of a PDF") {
    CHECK(pdf(onePage("BT /F1 10 Tf 50 700 Td (Two) Tj 30 0 Td (words) Tj 0 -40 Td (New paragraph) Tj ET")) == "Two words\nNew paragraph");
    CHECK(pdf(onePage("BT /F1 10 Tf [(k)20(erned)-400(apart)] TJ ET")) == "kerned apart");
    CHECK(pdf(onePage("BT /F1 10 Tf (\\101\\(b\\)) Tj <20634420> Tj ET")) == "A(b) cD");
    // An object that is defined again later replaces the first one, as when a PDF is edited.
    const std::string edited = onePage("BT /F1 10 Tf (old) Tj ET", "4 0 obj <</Length 26>> stream\nBT /F1 10 Tf (new text) Tj ET\nendstream endobj\n");
    CHECK(pdf(edited) == "new text");
}

TEST_CASE("reads fonts, forms and encodings of the less common kinds") {
    const auto with = [](const std::string& font, const std::string& content, const std::string& more = "") {
        return pdf(onePage(content, "5 0 obj <</Type/Font " + font + ">> endobj\n" + more));
    };
    const auto stream = [](int id, const std::string& data, const std::string& keys = "") {
        return std::to_string(id) + " 0 obj <<" + keys + "/Length " + std::to_string(data.size()) + ">> stream\n" + data + "\nendstream endobj\n";
    };
    // Glyph names, including ligatures and code points.
    CHECK(with("/Subtype/Type1 /Encoding <</Differences [1 /fi /emdash /uni00E9 /u20AC 65 /B]>>", "BT /F1 10 Tf (\\1x\\2\\3\\4A) Tj ET") == "fix—é€B");
    // Letters that are drawn and named after their code.
    CHECK(with("/Subtype/Type3 /FontMatrix [0.01 0 0 0.01 0 0] /FirstChar 72 /Widths [50 50] /Encoding <</Differences [72 /a72 /a73]>>",
               "BT /F1 10 Tf (HI) Tj ET") == "HI");
    // Two bytes per character, translated by a map in the file.
    const std::string map = stream(6, "1 beginbfchar <0001> <0048> endbfchar 2 beginbfrange <0002> <0004> <0061> <0005> <0006> [<00660066> <D83DDE00>] endbfrange");
    const std::string wide = "/Subtype/Type0 /Encoding/Identity-H /ToUnicode 6 0 R /DescendantFonts [<</DW 500 /W [1 [600 600] 3 4 700]>>]";
    CHECK(with(wide, "BT /F1 10 Tf <000100020003000400050006> Tj ET", map) == "Habcff😀");
    // The same with one byte per character, as the file's own code map says.
    const std::string narrow = "/Subtype/Type0 /Encoding 7 0 R /ToUnicode 6 0 R /DescendantFonts [<<>>]";
    CHECK(with(narrow, "BT /F1 10 Tf <0102> Tj ET", map + stream(7, "1 begincodespacerange <00> <ff> endcodespacerange")) == "Ha");

    // A page description within another, and what someone typed into a form.
    std::string page = onePage("/X Do BT /F1 10 Tf 0 -50 Td (Name:) Tj ET", stream(8, "BT /F1 10 Tf (Heading) Tj ET", "/Subtype/Form /Matrix [1 0 0 1 0 700] ") +
                                   stream(9, "BT /F1 10 Tf (Ada Lovelace) Tj ET", "/Subtype/Form /Resources <</Font <</F1 5 0 R>>>> "));
    page.replace(page.find("/Contents"), 9, "/Annots [<</Subtype/Widget /AP <</N 9 0 R>>>>] /Contents");
    page.replace(page.find("<</Font"), 7, "<</XObject <</X 8 0 R>> /Font");
    CHECK(pdf(page) == "Heading\nName:\nAda Lovelace");

    std::string packed = onePage("");
    packed.erase(packed.find("4 0 obj"));
    const std::string rest = "5 0 obj <</Type/Font /Subtype/Type1 /Encoding/MacRomanEncoding>> endobj trailer <</Root 1 0 R>>";
    CHECK(pdf(packed + stream(4, R"~(6<#'\7PQ#?0Ha>,+=M2;@r#Xd+EV1>F=A>3C*5rE~>)~", "/Filter/ASCII85Decode ") + rest) == "packed text");
    CHECK(pdf(packed + stream(4, "4254202f463120313020546620287061636b656420746578742920546a204554>", "/Filter[/ASCIIHexDecode] ") + rest) == "packed text");
    CHECK(pdf(packed + "4 0 obj <</Length 3>> stream\nBI /W 1 ID \x01\x02 EI BT /F1 10 Tf (wrong length) ' ET\nendstream endobj\n" + rest) == "wrong length");
}

TEST_CASE("says why a file cannot be read") {
    const auto reason = [](std::string_view data, std::string_view kind) -> std::string {
        try {
            extract(bytes(data), kind);
        } catch (const Error& e) {
            return e.what();
        }
        return "";
    };
    CHECK(contains(reason(onePage("0 0 m 10 10 l S"), ".pdf"), "may be a scan"));
    std::string locked = onePage("BT /F1 10 Tf (x) Tj ET");
    locked.insert(locked.find("/Root"), "/Encrypt 9 0 R ");
    CHECK(contains(reason(locked, ".pdf"), "protected"));
    CHECK(contains(reason("hello", ".pdf"), "not a PDF"));
    CHECK(contains(reason(std::string(100, 'x'), ".docx"), "not a Word document"));
    CHECK(contains(reason("\xff\xfe\xff", ".html"), "no text"));
    CHECK(contains(reason("caf\xe9", ".txt"), "UTF-8"));
}

TEST_CASE("hostile PDFs end in an answer or an error, not in a crash or an endless loop") {
    // A page tree and a form that contain themselves.
    std::string loop = onePage("BT /F1 10 Tf (x) Tj ET");
    loop.replace(loop.find("[3 0 R]"), 7, "[3 0 R 2 0 R]");
    CHECK(pdf(loop) == "x");
    CHECK_THROWS_AS(pdf(onePage("BT /F1 10 Tf ") + std::string(100000, '[')), Error);
    CHECK_THROWS_AS(pdf("%PDF-1.4\n1 0 obj " + std::string(100000, '[')), Error);

    std::mt19937 rng(5);
    for (const char* name : {"office.pdf", "browser.pdf", "word.docx"}) {
        const fs::path p = kRoot / "tests/files" / name;
        const Bytes good = readFile(p);
        for (int round = 0; round < 150; ++round) {
            Bytes bad = good;
            if (round % 3 == 0) bad.resize(rng() % bad.size());
            else
                for (int i = 0; i < 20; ++i) bad[rng() % bad.size()] = static_cast<uint8_t>(rng());
            std::string text;
            try {
                text = extract(bad, p.extension().string()).text;
            } catch (const Error&) {
            }
            CHECK(uni::isValidUtf8(text));
        }
    }
}

TEST_CASE("a small PDF that describes a huge one is refused") {
    std::string numbers, entries, uses, blanks(1 << 20, ' ');
    for (int i = 0; i < 100'000; ++i) numbers += "1 ";
    // Many objects that all lie at the same place.
    int offset = 0;
    for (int i = 0; i < 200; ++i) entries += std::to_string(100 + i) + " 0 ";
    offset = static_cast<int>(entries.size());
    const std::string packed = entries + "[" + numbers + "]";
    const std::string objects = "9 0 obj <</Type/ObjStm /N 200 /First " + std::to_string(offset) + " /Length " + std::to_string(packed.size()) +
                                ">> stream\n" + packed + "\nendstream endobj\n";
    CHECK_THROWS_AS(pdf(onePage("", objects)), Error);
    // One long list between two operators.
    std::string list = "[";
    for (int i = 0; i < 11; ++i) list += numbers;
    CHECK_THROWS_AS(pdf(onePage(list + "] TJ")), Error);
    // One part of a page, drawn again and again.
    for (int i = 0; i < 2000; ++i) uses += "/X Do ";
    std::string page = onePage(uses, "9 0 obj <</Subtype/Form /Length " + std::to_string(blanks.size()) + ">> stream\n" + blanks + "\nendstream endobj\n");
    page.replace(page.find("/Font"), 5, "/XObject <</X 9 0 R>> /Font");
    CHECK_THROWS_AS(pdf(page), Error);
}

TEST_CASE("keeps identifiers whole that a line or a hyphen divides") {
    const auto lines = [](const std::string& a, const std::string& b) {
        return pdf(onePage("BT /F1 10 Tf 50 700 Td (" + a + ") Tj 0 -12 Td (" + b + ") Tj ET"));
    };
    CHECK(lines("See SC-", "13 for more") == "See SC-13 for more");
    CHECK(lines("a con-", "trol") == "a control");
    CHECK(lines("page 3 -", "4 of 5") == "page 3 - 4 of 5");
    // Bold letters that are drawn twice.
    CHECK(pdf(onePage("BT /F1 10 Tf 50 700 Td (B) Tj ET BT /F1 10 Tf 50.3 700 Td (B) Tj ET BT /F1 10 Tf 55.2 700 Td (ell) Tj ET")) == "Bell");
}

TEST_CASE("keeps the text behind careless markup") {
    const auto html = [](const char* s) { return extract(bytes(s), ".html").text; };
    CHECK(html("<a href=\"x.html\"\">Seven years.</a><p>Next.</p>") == "Seven years.\nNext.");
    CHECK(html("<p title=\"the 5\" rule\">Rule.</p><p>More.</p>") == "Rule.\n\nMore.");
    CHECK(html("<p>before</p><svg width=\"1\"/><p>after</p>") == "before\n\nafter");
    CHECK(html("<p title = '>'>x</p>") == "x");
}

TEST_CASE("the structure for screen readers does not count against a large PDF") {
    std::string tree;
    for (int i = 0; i < 700'000; ++i) tree += "9 0 obj<</Type/StructElem/A[1 2 3 4]>>endobj\n";
    CHECK(pdf(onePage("BT /F1 10 Tf 50 700 Td (will) Tj ET", tree)) == "will");
}

TEST_CASE("one file or name given twice does not stop an import") {
    TempDir t;
    for (const char* f : {"a", "b"}) {
        fs::create_directories(t.path / f / "docs");
        std::ofstream(t.path / f / "docs/p.txt") << "text of " << f;
    }
    const auto r = loadFiles({t.path / "a/docs", t.path / "a/docs/p.txt", t.path / "b/docs"}, Acl{Level::Public, {"*"}, {}});
    REQUIRE(r.docs.size() == 1);
    CHECK(r.docs[0].text == "text of a");
    CHECK(r.skipped.size() == 1);
}

TEST_CASE("reads letters that web pages write as names") {
    const auto html = [](const char* s) { return extract(bytes(s), ".html").text; };
    CHECK(html("&iacute;ndice &Aring;rhus &frac34; &alpha;&Omega; &Eta; &nbsp;x &; &unknown;") == "\u00EDndice \u00C5rhus \u00BE \u03B1\u03A9 \u0397 x &; &unknown;");
}

TEST_CASE("imports a folder, and lists what could not be read") {
    TempDir dir;
    const fs::path hr = dir.path / "hr", legal = dir.path / "legal";
    fs::create_directories(hr / "2026");
    fs::create_directories(legal);
    fs::copy_file(kRoot / "tests/files/columns.pdf", hr / "2026" / "Backups.PDF");
    const auto write = [](const fs::path& p, std::string_view s) { writeFileAtomic(p, bytes(s)); };
    write(hr / "plan.txt", "The hiring plan.");
    write(legal / "plan.txt", "The merger plan.");
    write(hr / "utf16.txt", std::string_view("\xff\xfe" "h\0i\0", 6));
    write(hr / "broken.pdf", "not really");
    write(hr / "picture.png", "?");

    const Acl acl{Level::Internal, {"hr"}, {}};
    const FolderImport in = loadFiles(hr, acl);
    std::vector<std::string> ids;
    for (auto& d : in.docs) {
        ids.push_back(d.id);
        CHECK(d.acl == acl);
    }
    CHECK(ids == std::vector<std::string>{"hr/2026/Backups.PDF", "hr/plan.txt", "hr/utf16.txt"});
    CHECK(in.docs[0].title == "Backups");
    CHECK(in.docs[2].text == "hi");
    REQUIRE(in.skipped.size() == 1);
    CHECK(in.skipped[0].first == "hr/broken.pdf");
    CHECK(in.otherKinds == 1);

    // The same file name in another folder is another document.
    CHECK(loadFiles(legal / "", acl).docs[0].id == "legal/plan.txt");
    CHECK(loadFiles(legal / "plan.txt", acl).docs[0].id == "legal/plan.txt");
    CHECK_THROWS_AS(loadFiles(dir.path / "missing", acl), Error);
}

TEST_CASE("measures public benchmarks in the BEIR layout") {
    TempDir dir;
    const auto write = [&](const char* name, std::string_view s) { writeFileAtomic(dir.path / name, bytes(s)); };
    write("corpus.jsonl",
          "{\"_id\":\"a\",\"title\":\"Tides\",\"text\":\"The moon pulls the sea.\"}\n"
          "{\"_id\":\"b\",\"title\":\"\",\"text\":\"Bread needs flour, water, salt and yeast.\"}\n");
    write("queries.jsonl", "{\"_id\":\"1\",\"text\":\"what is bread made of\"}\n{\"_id\":\"2\",\"text\":\"not judged\"}\n");
    write("test.tsv", "query-id\tcorpus-id\tscore\n1\tb\t1\n");
    ThreadPool pool(2);
    CHECK(runBeir(model(), pool, dir.path, dir.path / "runs", 1.0, {}) == 0);
    CHECK(readTextFile(dir.path / "runs" / (dir.path.filename().string() + ".hybrid.run")).starts_with("1 Q0 b 1 "));
    write("test.tsv", "query-id\tcorpus-id\tscore\n1\ta\t1\n");  // now the best result is wrong
    CHECK(runBeir(model(), pool, dir.path, {}, 1.0, {}) == 1);
}

TEST_SUITE_END();
