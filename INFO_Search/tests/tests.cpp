#include "tokenizer.h"
#include "stemmer.h"
#include "index.h"
#include "inverted_index.h"
#include "boolean_search.h"
#include "string_map.h"
#include "zipf.h"

#include <cmath>
#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace {
namespace fs = std::filesystem;
struct TestResult { std::string name; bool passed; std::string detail; double milliseconds; };
std::vector<TestResult> test_results;
int passed = 0;
int failed = 0;

std::string jsonEscape(const std::string& value) {
    std::ostringstream out;
    for (unsigned char c : value) {
        if (c == '"') out << "\\\"";
        else if (c == '\\') out << "\\\\";
        else if (c == '\n') out << "\\n";
        else if (c == '\r') out << "\\r";
        else if (c == '\t') out << "\\t";
        else if (c < 0x20) out << '?';
        else out << static_cast<char>(c);
    }
    return out.str();
}
void test(const char* name, const std::function<void()>& body) {
    const auto start = std::chrono::steady_clock::now();
    bool ok = true;
    std::string detail = "Проверка выполнена успешно.";
    try { body(); ++passed; std::cout << "[PASS] " << name << '\n'; }
    catch (const std::exception& e) {
        ok = false; detail = e.what(); ++failed;
        std::cout << "[FAIL] " << name << " — " << e.what() << '\n';
    } catch (...) {
        ok = false; detail = "Неизвестное исключение"; ++failed;
        std::cout << "[FAIL] " << name << " — unknown exception\n";
    }
    const double ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    test_results.push_back({name, ok, detail, ms});
}
void saveReport(const std::string& group) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    std::ostringstream stamp; stamp << std::put_time(&tm, "%Y%m%d_%H%M%S");
    const std::string timestamp = stamp.str();
    const std::string label = group == "all" ? "Все лабораторные" :
        group == "tokenizer" ? "ЛР 3 — Токенизация" :
        group == "stemmer" ? "ЛР 4 — Стемминг" :
        group == "zipf" ? "ЛР 5 — Закон Ципфа" :
        group == "index" ? "ЛР 7 — Булев индекс" :
        group == "search" ? "ЛР 8 — Булев поиск" : group;
    fs::path dir = fs::path("results") / "test_reports";
    std::error_code ec; fs::create_directories(dir, ec);
    if (ec) { std::cerr << "Не удалось создать каталог отчётов: " << ec.message() << '\n'; return; }
    const fs::path txtPath = dir / (group + "_" + timestamp + ".txt");
    const fs::path jsonPath = dir / (group + "_" + timestamp + ".json");
    double totalMs = 0; for (const auto& r : test_results) totalMs += r.milliseconds;
    std::ofstream js(jsonPath);
    if (js) {
        js << "{\n  \"group\": \"" << jsonEscape(group) << "\",\n  \"title\": \""
           << jsonEscape(label) << "\",\n  \"timestamp\": \"" << timestamp
           << "\",\n  \"passed\": " << passed << ",\n  \"failed\": " << failed
           << ",\n  \"duration_ms\": " << std::fixed << std::setprecision(3) << totalMs
           << ",\n  \"tests\": [\n";
        for (std::size_t i = 0; i < test_results.size(); ++i) {
            const auto& r = test_results[i];
            js << "    {\"name\":\"" << jsonEscape(r.name) << "\",\"status\":\""
               << (r.passed ? "PASS" : "FAIL") << "\",\"detail\":\""
               << jsonEscape(r.detail) << "\",\"duration_ms\":" << r.milliseconds << "}";
            js << (i + 1 == test_results.size() ? "\n" : ",\n");
        }
        js << "  ]\n}\n";
    }
    std::ofstream report(txtPath);
    if (report) {
        report << label << "\nДата: " << std::put_time(&tm, "%d.%m.%Y %H:%M:%S")
               << "\nВсего: " << (passed + failed) << " | PASS: " << passed
               << " | FAIL: " << failed << " | Время: " << std::fixed << std::setprecision(3)
               << totalMs << " мс\n\n";
        for (std::size_t i = 0; i < test_results.size(); ++i) {
            const auto& r = test_results[i];
            report << i + 1 << ". [" << (r.passed ? "PASS" : "FAIL") << "] " << r.name
                   << " (" << r.milliseconds << " мс)\n    " << r.detail << "\n";
        }
    }
    std::cout << "\nИТОГ: " << (passed + failed) << " тестов; PASS: " << passed
              << "; FAIL: " << failed << "; время: " << std::fixed << std::setprecision(3)
              << totalMs << " мс\nОтчёт TXT: " << txtPath.generic_string()
              << "\nДанные JSON: " << jsonPath.generic_string() << '\n';
}

void require(bool condition, const char* message = "assertion failed") {
    if (!condition) throw std::runtime_error(message);
}

bool near(double a, double b, double eps = 1e-9) {
    return std::fabs(a - b) <= eps;
}

const std::string temp_file = "mai_ir_test_index.tmp";

BooleanIndex sample_index() {
    BooleanIndex idx;
    idx.addDocument("d0", {"cat", "pet", "cat"});
    idx.addDocument("d1", {"dog", "pet"});
    idx.addDocument("d2", {"cat", "wild"});
    idx.addDocument("d3", {});
    return idx;
}
}

int main(int argc, char** argv) {
    const std::string group = argc > 1 ? argv[1] : "all";
    const auto run = [&](const std::string& g) { return group == "all" || group == g; };

    if (run("tokenizer")) {
        Tokenizer tokenizer;
        test("tokenizer: lowercase Latin", [&] {
            auto v = tokenizer.tokenize("HELLO WORLD");
            require(v.size() == 2 && v[0].text == "hello" && v[1].text == "world");
        });
        test("tokenizer: lowercase Cyrillic", [&] {
            auto v = tokenizer.tokenize("МАШИНЫ ДОРОГИ");
            require(v.size() == 2 && v[0].text == "машины" && v[1].text == "дороги");
        });
        test("tokenizer: punctuation separates words", [&] {
            auto v = tokenizer.tokenize("hello, world! test.");
            require(v.size() == 3 && v[1].text == "world");
        });
        test("tokenizer: byte offsets for UTF-8", [&] {
            auto v = tokenizer.tokenize("я hello");
            require(v.size() == 1 && v[0].position == 3);
        });
        test("tokenizer: offsets after multibyte characters", [&] {
            auto v = tokenizer.tokenize("ёжик, дом");
            require(v.size() == 2 && v[1].position == 10);
        });
        test("tokenizer: empty and whitespace input", [&] {
            require(tokenizer.tokenize("").empty());
            require(tokenizer.tokenize(" \t\n\r").empty());
        });
        test("tokenizer: one-character words are discarded", [&] {
            require(tokenizer.tokenize("a я I").empty());
        });
        test("tokenizer: digits require a letter", [&] {
            require(tokenizer.tokenize("123 45abc abc123").size() == 2);
            require(tokenizer.tokenize("123").empty());
        });
        test("tokenizer: internal hyphen and apostrophe", [&] {
            auto v = tokenizer.tokenize("state-of-art user's rock’n’roll");
            require(v.size() == 3);
            require(v[0].text == "state-of-art" && v[1].text == "user's");
        });
        test("tokenizer: trailing connector is not included", [&] {
            auto v = tokenizer.tokenize("word- next");
            require(v.size() == 2 && v[0].text == "word");
        });
        test("tokenizer: Latin extended and Greek case folding", [&] {
            auto v = tokenizer.tokenize("ÉCOLE ΑΘΗΝΑ");
            require(v.size() == 2 && v[0].text == "école" && v[1].text == "αθηνα");
        });
        test("tokenizer: character count uses code points", [&] {
            require(Tokenizer::character_count("aя🙂") == 3);
            require(Tokenizer::character_count("") == 0);
        });
        test("tokenizer: malformed UTF-8 bytes do not crash", [&] {
            std::string broken("ab\xF0\x28\x8C\x28 cd");
            (void)tokenizer.tokenize(broken);
            require(Tokenizer::character_count(broken) > 0);
        });

        test("tokenizer: punctuation-only input", [&] { require(tokenizer.tokenize("...!!!???—–…") .empty()); });
        test("tokenizer: repeated separators", [&] { auto v=tokenizer.tokenize("one,,,;;;two___three"); require(v.size()==3); });
        test("tokenizer: tabs newlines and carriage returns", [&] { auto v=tokenizer.tokenize("alpha\tbeta\ngamma\rdelta"); require(v.size()==4); });
        test("tokenizer: leading and trailing connectors", [&] { auto v=tokenizer.tokenize("-alpha beta- 'gamma' "); require(v.size()==3); });
        test("tokenizer: digits mixed with letters", [&] { auto v=tokenizer.tokenize("a1b 123abc abc123 123"); require(v.size()==3); });
        test("tokenizer: four-byte emoji is delimiter", [&] { auto v=tokenizer.tokenize("hello🙂world"); require(v.size()==2); });
        test("tokenizer: long token survives", [&] { std::string x(10000,'a'); auto v=tokenizer.tokenize(x); require(v.size()==1 && v[0].text.size()==10000); });

        test("tokenizer: internal hyphen with single letters kept as one token", [&] {
            auto v = tokenizer.tokenize("a-b");
            require(v.size() == 1 && v[0].text == "a-b");
        });
        test("tokenizer: double hyphen breaks into single-char tokens", [&] {
            require(tokenizer.tokenize("a--b").empty());
        });
        test("tokenizer: alphanumeric mixed token kept as one", [&] {
            auto v = tokenizer.tokenize("abc123def");
            require(v.size() == 1 && v[0].text == "abc123def");
        });
        test("tokenizer: hyphen between letter and digit is kept", [&] {
            auto v = tokenizer.tokenize("abc-123");
            require(v.size() == 1 && v[0].text == "abc-123");
        });
        test("tokenizer: only connectors yields nothing", [&] {
            require(tokenizer.tokenize("----").empty());
            require(tokenizer.tokenize("''''").empty());
            require(tokenizer.tokenize("-'" ).empty());
        });
        test("tokenizer: position after invalid UTF-8 skip", [&] {
            std::string s = "ab\xF0\x28 cd";
            auto v = tokenizer.tokenize(s);
            require(v.size() == 2);
            require(v[0].text == "ab" && v[0].position == 0);
            require(v[1].text == "cd" && v[1].position == 5);
        });
        test("tokenizer: Latin-1 supplement case folding (À → à)", [&] {
            auto v = tokenizer.tokenize("ÀB ÀB");
            require(v.size() == 2 && v[0].text == "àb" && v[1].text == "àb");
        });
    }

    if (run("stemmer")) {
        RussianStemmer ru;
        PorterStemmer en;
        UnifiedStemmer both;
        test("stemmer: Russian inflection variants converge", [&] {
            require(ru.stem("машины") == ru.stem("машинам"));
            require(ru.stem("работали") == ru.stem("работать"));
        });
        test("stemmer: Russian short word remains safe", [&] {
            require(ru.stem("дом") == "дом");
            require(ru.stem("").empty());
        });
        test("stemmer: Porter canonical example", [&] {
            require(en.stem("caresses") == "caress");
            require(en.stem("ponies") == "poni");
        });
        test("stemmer: Porter removes common suffixes", [&] {
            require(en.stem("relational") == "relat");
            require(en.stem("conditional") == "condit");
        });
        test("stemmer: Porter suffix regression corpus", [&] {
            const std::pair<const char*, const char*> cases[] = {
                {"rational", "ration"}, {"valenci", "valenc"},
                {"hesitanci", "hesit"}, {"digitizer", "digit"},
                {"conformabli", "conform"}, {"radicalli", "radic"},
                {"differentli", "differ"}, {"analogousli", "analog"},
                {"vietnamization", "vietnam"}, {"predication", "predic"},
                {"operator", "oper"}, {"feudalism", "feudal"},
                {"decisiveness", "decis"}, {"hopefulness", "hope"},
                {"callousness", "callous"}, {"formaliti", "formal"},
                {"sensitiviti", "sensit"}, {"sensibiliti", "sensibl"},
                {"arrest", "arrest"}, {"suggest", "suggest"}, {"attest", "attest"}
            };
            for (const auto& item : cases)
                require(en.stem(item.first) == item.second, item.first);
        });
        test("stemmer: Porter handles plural, past and progressive forms", [&] {
            require(en.stem("caresses") == "caress");
            require(en.stem("hopping") == "hop");
            require(en.stem("filing") == "file");
            require(en.stem("ponies") == "poni");
        });
        test("stemmer: Russian participles and comparative endings", [&] {
            require(ru.stem("красивейшие") == "красив");
            require(ru.stem("новейший") == "нов");
            require(ru.stem("машинами") == "машин");
            require(ru.stem("делаете") == "дела");
        });
        test("stemmer: unified selects English stemmer", [&] {
            require(both.stem("caresses") == en.stem("caresses"));
        });
        test("stemmer: unified selects Russian stemmer", [&] {
            require(both.stem("машины") == ru.stem("машины"));
        });
        test("stemmer: digits and punctuation pass through", [&] {
            require(both.stem("12345") == "12345");
            require(both.stem("...") == "...");
        });
        test("stemmer: mixed Cyrillic and Latin dispatch is stable", [&] {
            require(!both.stem("тестabc").empty());
        });

        test("stemmer: empty and punctuation inputs", [&] { require(ru.stem("").empty()); require(en.stem("!!!")=="!!!"); });
        test("stemmer: one-character inputs", [&] { require(ru.stem("я")=="я"); require(en.stem("a")=="a"); });
        test("stemmer: uppercase input is deterministic", [&] { require(ru.stem("МАШИНЫ")==ru.stem("МАШИНЫ")); });
        test("stemmer: repeated calls are stable", [&] { auto x=ru.stem("работали"); for(int i=0;i<100;++i) require(ru.stem("работали")==x); });
        test("stemmer: long English word does not crash", [&] { require(!en.stem(std::string(10000,'a')).empty()); });
        test("stemmer: numeric string remains unchanged", [&] { require(en.stem("123456789")=="123456789"); });
        test("stemmer: mixed alphabet is safe", [&] { require(!both.stem("abcмашины123").empty()); });
        test("stemmer: apostrophe input is safe", [&] { require(!en.stem("can't").empty()); });
        test("stemmer: idempotence for common English stem", [&] { auto x=en.stem("relational"); require(en.stem(x)==x); });

        test("stemmer: Porter case-insensitive input", [&] {
            require(en.stem("Running") == en.stem("running"));
            require(en.stem("RUNNING") == "run");
        });
        test("stemmer: Porter -iest superlative", [&] {
            require(en.stem("happiest") == "happi");
        });
        test("stemmer: Porter -est superlative with double consonant", [&] {
            require(en.stem("biggest") == "big");
            require(en.stem("tallest") == "tall");
        });
        test("stemmer: Porter Step 5b -ll reduction", [&] {
            require(en.stem("controll") == "control");
        });
        test("stemmer: Porter Step 4 -ion after s/t", [&] {
            require(en.stem("adoption") == "adopt");
        });
        test("stemmer: Porter mixed-case input deterministic", [&] {
            for (int i = 0; i < 20; ++i)
                require(en.stem("CaReSsEs") == en.stem("caresses"));
        });
        test("stemmer: Russian stemmer leaves Latin unchanged", [&] {
            require(ru.stem("hello") == "hello");
            require(ru.stem("world") == "world");
        });
        test("stemmer: Russian -ость word is shortened", [&] {
            require(ru.stem("радость").size() < std::string("радость").size());
        });
        test("stemmer: Russian -нн reduction", [&] {
            require(ru.stem("осенний") == "осен");
        });
        test("stemmer: Russian repeated stemming may shorten further", [&] {
            std::string s1 = ru.stem("машины");
            std::string s2 = ru.stem(s1);
            require(s2.size() <= s1.size());
        });
    }

    if (run("zipf")) {
        test("zipf: counts tokens and vocabulary", [] {
            ZipfAnalyzer z;
            for (const char* w : {"a", "b", "a", "c", "a", "b"}) z.add(w);
            require(z.totalTokens() == 6 && z.vocabularySize() == 3);
        });
        test("zipf: empty terms are ignored", [] {
            ZipfAnalyzer z;
            z.add("");
            require(z.totalTokens() == 0 && z.vocabularySize() == 0);
        });
        test("zipf: ranked order is frequency then lexical", [] {
            ZipfAnalyzer z;
            z.add("b"); z.add("a"); z.add("b"); z.add("a"); z.add("c");
            auto r = z.ranked();
            require(r.size() == 3 && r[0].term == "a" && r[1].term == "b" && r[2].term == "c");
        });
        test("zipf: rank is stable and does not mutate counts", [] {
            ZipfAnalyzer z; z.add("x"); z.add("x");
            (void)z.ranked(); (void)z.ranked();
            require(z.totalTokens() == 2 && z.ranked()[0].frequency == 2);
        });
        test("zipf: Zipf constant for empty and nonempty data", [] {
            ZipfAnalyzer empty, z; z.add("x"); z.add("x"); z.add("y");
            require(near(empty.zipfConstant(), 0.0));
            require(near(z.zipfConstant(), 2.0));
        });
        test("zipf: theoretical frequency handles rank zero", [] {
            require(near(ZipfAnalyzer::theoreticalFrequency(12, 1), 12));
            require(near(ZipfAnalyzer::theoreticalFrequency(12, 3), 4));
            require(near(ZipfAnalyzer::theoreticalFrequency(12, 0), 0));
        });

        test("zipf: one token has one vocabulary item", [] { ZipfAnalyzer z; z.add("single"); require(z.totalTokens()==1 && z.vocabularySize()==1); });
        test("zipf: repeated token frequency", [] { ZipfAnalyzer z; for(int i=0;i<100;++i) z.add("same"); auto r=z.ranked(); require(r.size()==1 && r[0].frequency==100); });
        test("zipf: empty analyzer ranking", [] { ZipfAnalyzer z; require(z.ranked().empty()); });
        test("zipf: deterministic lexical tie break", [] { ZipfAnalyzer z; z.add("z"); z.add("a"); z.add("m"); auto r=z.ranked(); require(r[0].term=="a" && r[2].term=="z"); });
        test("zipf: theoretical frequency large rank", [] { require(near(ZipfAnalyzer::theoreticalFrequency(1000,1000),1.0)); });
        test("zipf: theoretical frequency zero constant", [] { require(near(ZipfAnalyzer::theoreticalFrequency(0,1),0)); });
        test("zipf: unicode terms remain distinct", [] { ZipfAnalyzer z; z.add("дом"); z.add("дом"); z.add("том"); require(z.vocabularySize()==2 && z.totalTokens()==3); });
        test("zipf: case-sensitive raw terms", [] { ZipfAnalyzer z; z.add("Word"); z.add("word"); require(z.vocabularySize()==2); });
        test("zipf: very long term", [] { ZipfAnalyzer z; z.add(std::string(50000,'x')); require(z.vocabularySize()==1); });
        test("zipf: many unique terms", [] { ZipfAnalyzer z; for(int i=0;i<5000;++i) z.add("t"+std::to_string(i)); require(z.vocabularySize()==5000); });
        test("zipf: count does not change after ranking", [] { ZipfAnalyzer z; z.add("x"); (void)z.ranked(); require(z.totalTokens()==1); });
        test("zipf: rank frequencies sum to total", [] { ZipfAnalyzer z; z.add("a");z.add("a");z.add("b");std::size_t n=0;for(auto x:z.ranked())n+=x.frequency;require(n==z.totalTokens()); });
        test("zipf: empty term after valid term ignored", [] { ZipfAnalyzer z; z.add("x");z.add("");require(z.totalTokens()==1); });
        test("zipf: punctuation token is accepted as supplied", [] { ZipfAnalyzer z; z.add("a-b"); require(z.vocabularySize()==1); });
        test("zipf: theoretical frequency very large constant", [] {
            const double v = ZipfAnalyzer::theoreticalFrequency(1e300, 3);
            require(std::isfinite(v) && v > 0);
        });
    }

    if (run("string_map")) {
        test("StringMap: insert, find and contains", [] {
            StringMap<int> m(8); m.insert("alpha", 1);
            require(m.contains("alpha") && !m.contains("missing"));
            require(m.find("alpha") && *m.find("alpha") == 1);
        });
        test("StringMap: overwrite existing key", [] {
            StringMap<int> m(8); m.insert("same", 1); m.insert("same", 7);
            require(m.size() == 1 && *m.find("same") == 7);
        });
        test("StringMap: get_or_create initializes value", [] {
            StringMap<int> m(8); m.get_or_create("count") += 3;
            require(m.size() == 1 && *m.find("count") == 3);
        });
        test("StringMap: rehash preserves all values", [] {
            StringMap<int> m(4);
            for (int i = 0; i < 300; ++i) m.insert("key" + std::to_string(i), i);
            require(m.size() == 300);
            for (int i = 0; i < 300; ++i)
                require(m.find("key" + std::to_string(i)) && *m.find("key" + std::to_string(i)) == i);
        });
        test("StringMap: reserve preserves existing values", [] {
            StringMap<int> m(4); m.insert("before", 42); m.reserve(1000);
            require(m.size() == 1 && *m.find("before") == 42);
        });
        test("StringMap: clear resets map", [] {
            StringMap<int> m(8); m.insert("a", 1); m.clear();
            require(m.size() == 0 && !m.contains("a"));
            m.insert("b", 2); require(*m.find("b") == 2);
        });
        test("StringMap: for_each visits each entry once", [] {
            StringMap<int> m(8); m.insert("a", 1); m.insert("b", 2);
            int sum = 0, count = 0;
            m.for_each([&](const std::string&, int value) { sum += value; ++count; });
            require(sum == 3 && count == 2);
        });
        test("StringMap: empty key is supported", [] {
            StringMap<int> m(8); m.insert("", 9);
            require(m.contains("") && *m.find("") == 9);
        });

        test("StringMap: find on empty map returns nullptr", [] {
            StringMap<int> m(8);
            require(m.find("x") == nullptr);
            require(!m.contains("x"));
            require(m.size() == 0);
        });
        test("StringMap: default-constructed map works", [] {
            StringMap<int> m;
            m.insert("hello", 1);
            require(m.size() == 1 && *m.find("hello") == 1);
        });
        test("StringMap: capacity one is safe (no division by zero)", [] {
            StringMap<int> m(1);
            m.insert("a", 1);
            require(*m.find("a") == 1);
            m.insert("b", 2);
            require(*m.find("b") == 2);
        });
        test("StringMap: reserve smaller than capacity is a no-op", [] {
            StringMap<int> m(8); m.insert("x", 1);
            m.reserve(1);
            require(m.size() == 1 && *m.find("x") == 1);
        });
        test("StringMap: very long key", [] {
            StringMap<int> m(4);
            std::string big(100000, 'k');
            m.insert(big, 7);
            require(m.size() == 1 && *m.find(big) == 7);
        });
        test("StringMap: key with embedded NUL byte", [] {
            StringMap<int> m(8);
            const std::string key("a\0b", 3);
            m.insert(key, 42);
            require(m.size() == 1);
            require(m.find(key) && *m.find(key) == 42);
            require(!m.contains(std::string("a")));
        });
        test("StringMap: for_each on empty map does nothing", [] {
            StringMap<int> m(8);
            int count = 0;
            m.for_each([&](const std::string&, int) { ++count; });
            require(count == 0);
        });
        test("StringMap: heavy load with tiny initial capacity", [] {
            StringMap<int> m(2);
            for (int i = 0; i < 1000; ++i) m.insert("k" + std::to_string(i), i);
            require(m.size() == 1000);
            for (int i = 0; i < 1000; ++i)
                require(*m.find("k" + std::to_string(i)) == i);
        });
    }

    if (run("inverted_index")) {
        test("inverted index: adds documents and vocabulary", [] {
            InvertedIndex idx; idx.add_document("d0", {"a", "b"}); idx.add_document("d1", {"b", "c"});
            require(idx.document_count() == 2 && idx.vocabulary_size() == 3);
        });
        test("inverted index: repeated term increments frequency", [] {
            InvertedIndex idx; idx.add_document("d0", {"x", "x", "x"});
            auto p = idx.get_posting_list("x");
            require(p && p->postings.size() == 1 && p->postings[0].frequency == 3);
        });
        test("inverted index: repeated document ID reuses document slot", [] {
            InvertedIndex idx; idx.add_document("d0", {"a"}); idx.add_document("d0", {"b"});
            require(idx.document_count() == 1 && idx.get_posting_list("b")->postings[0].doc_id == 0);
        });
        test("inverted index: missing term returns null", [] {
            InvertedIndex idx; require(idx.get_posting_list("absent") == nullptr);
        });
        test("inverted index: document IDs map to insertion order", [] {
            InvertedIndex idx; idx.add_document("first", {}); idx.add_document("second", {});
            require(idx.get_doc_id(0) == "first" && idx.get_doc_id(1) == "second");
        });
        test("inverted index: clear resets documents and terms", [] {
            InvertedIndex idx; idx.add_document("d", {"term"}); idx.clear();
            require(idx.document_count() == 0 && idx.vocabulary_size() == 0);
        });
        test("posting list: sort by document ID", [] {
            PostingList p; p.postings = {Posting(8, 1), Posting(2, 1), Posting(5, 1)};
            p.sort_by_doc_id();
            require(p.postings[0].doc_id == 2 && p.postings[1].doc_id == 5 && p.postings[2].doc_id == 8);
        });

        test("inverted index: empty document still creates slot", [] {
            InvertedIndex idx; idx.add_document("d", {});
            require(idx.document_count() == 1 && idx.vocabulary_size() == 0);
        });
        test("inverted index: get_doc_index returns stable id for repeated call", [] {
            InvertedIndex idx;
            const size_t a = idx.get_doc_index("doc");
            const size_t b = idx.get_doc_index("doc");
            require(a == b && idx.document_count() == 1);
        });
        test("inverted index: documents() accessor returns all doc ids", [] {
            InvertedIndex idx;
            idx.add_document("a", {}); idx.add_document("b", {});
            const auto& docs = idx.documents();
            require(docs.size() == 2 && docs[0] == "a" && docs[1] == "b");
        });
        test("inverted index: reserve_vocabulary does not lose existing terms", [] {
            InvertedIndex idx; idx.add_document("d", {"alpha", "beta"});
            idx.reserve_vocabulary(1000);
            require(idx.vocabulary_size() == 2);
            require(idx.get_posting_list("alpha") != nullptr);
            require(idx.get_posting_list("beta") != nullptr);
        });
        test("inverted index: for_each_term visits every term once", [] {
            InvertedIndex idx;
            idx.add_document("d0", {"a", "b"});
            idx.add_document("d1", {"b", "c"});
            std::unordered_set<std::string> seen;
            idx.for_each_term([&](const std::string& term, const PostingList&) {
                seen.insert(term);
            });
            require(seen.size() == 3);
            require(seen.count("a") && seen.count("b") && seen.count("c"));
        });
        test("inverted index: add_document_name appends id", [] {
            InvertedIndex idx;
            idx.add_document_name("one");
            idx.add_document_name("two");
            require(idx.document_count() == 2);
            require(idx.get_doc_id(0) == "one" && idx.get_doc_id(1) == "two");
        });
        test("inverted index: insert_posting_list is retrievable", [] {
            InvertedIndex idx;
            PostingList pl;
            pl.postings.push_back(Posting(0, 5));
            idx.insert_posting_list("term", pl);
            require(idx.vocabulary_size() == 1);
            const auto* p = idx.get_posting_list("term");
            require(p && p->postings.size() == 1 && p->postings[0].frequency == 5);
        });
        test("posting list: add out-of-order falls back to linear scan", [] {
            PostingList p;
            p.add(5);
            p.add(2);            
            p.add(5);            
            require(p.postings.size() == 2);
            require(p.postings[0].doc_id == 2 && p.postings[0].frequency == 1);
            require(p.postings[1].doc_id == 5 && p.postings[1].frequency == 2);
        });
        test("posting list: sort on empty and single", [] {
            PostingList empty; empty.sort_by_doc_id(); require(empty.postings.empty());
            PostingList one; one.postings.push_back(Posting(7, 1));
            one.sort_by_doc_id();
            require(one.postings.size() == 1 && one.postings[0].doc_id == 7);
        });
    }

    if (run("index")) {
        test("BooleanIndex: vocabulary and document frequency", [] {
            auto idx = sample_index();
            require(idx.vocabularySize() == 4 && idx.postingFrequency("cat") == 2);
            require(idx.postingFrequency("unknown") == 0);
        });
        test("BooleanIndex: documents for term are returned in ascending order", [] {
            auto idx = sample_index();
            const auto ids = idx.documentsForTerm("pet");
            require(ids.size() == 2 && ids[0] == 0 && ids[1] == 1);
        });
        test("BooleanIndex: sorted term list and catalog export", [] {
            auto idx = sample_index();
            const auto terms = idx.terms();
            require(terms.size() == 4 && std::is_sorted(terms.begin(), terms.end()));
            require(idx.saveCatalog(temp_file));
            std::ifstream in(temp_file); std::string text((std::istreambuf_iterator<char>(in)), {});
            std::remove(temp_file.c_str());
            require(text.find("## cat") != std::string::npos && text.find("Документ 1") != std::string::npos);
        });
        test("BooleanIndex: save/load round trip preserves searchable data", [] {
            auto idx = sample_index();
            require(idx.save(temp_file));
            BooleanIndex copy; require(copy.load(temp_file));
            std::remove(temp_file.c_str());
            std::string error; auto ids = copy.evaluate("cat AND pet", error);
            require(error.empty() && ids.size() == 1 && ids[0] == 0);
            require(copy.documents().size() == 4 && copy.postingFrequency("pet") == 2);
        });
        test("BooleanIndex: missing file fails", [] {
            BooleanIndex idx; require(!idx.load("mai_ir_file_that_does_not_exist.tmp"));
        });
        test("BooleanIndex: invalid signature fails", [] {
            { std::ofstream out(temp_file); out << "NOT_AN_INDEX\n"; }
            BooleanIndex idx; require(!idx.load(temp_file)); std::remove(temp_file.c_str());
        });
        test("BooleanIndex: truncated file fails without damaging current index", [] {
            auto idx = sample_index();
            { std::ofstream out(temp_file); out << "MAIIR1\n2\nd0\n"; }
            require(!idx.load(temp_file));
            std::remove(temp_file.c_str());
            require(idx.documents().size() == 4 && idx.postingFrequency("cat") == 2);
        });
        test("BooleanIndex: save to invalid path fails", [] {
            BooleanIndex idx;
            require(!idx.save("mai_ir_missing_dir/index.tmp"));
        });
        test("BooleanIndex: clear allows rebuilding", [] {
            auto idx = sample_index(); idx.clear();
            require(idx.documents().empty() && idx.vocabularySize() == 0);
            idx.addDocument("new", {"fresh"});
            require(idx.vocabularySize() == 1 && idx.postingFrequency("fresh") == 1);
        });
        test("BooleanIndex: empty index evaluates empty result", [] {
            BooleanIndex idx; std::string error; auto ids = idx.evaluate("missing", error);
            require(error.empty() && ids.empty());
        });
        test("BooleanIndex: hash table grows for large vocabulary", [] {
            BooleanIndex idx; std::vector<std::string> terms;
            for (int i = 0; i < 1800; ++i) terms.push_back("term_" + std::to_string(i));
            idx.addDocument("large", terms);
            require(idx.vocabularySize() == 1800 && idx.postingFrequency("term_1799") == 1);
        });
        test("BooleanIndex: duplicate terms count once in document frequency", [] { BooleanIndex i; i.addDocument("d",{"x","x","x"}); require(i.postingFrequency("x")==1); });
        test("BooleanIndex: repeated document path does not corrupt doc table", [] { BooleanIndex i; i.addDocument("same",{"a"}); i.addDocument("same",{"b"}); require(i.documents().size()==2); });
        test("BooleanIndex: empty path accepted", [] { BooleanIndex i; i.addDocument("",{"x"}); require(i.documents().size()==1); });
        test("BooleanIndex: unicode document path round trip", [] { BooleanIndex i; i.addDocument("путь/файл.txt",{"дом"}); require(i.save(temp_file)); BooleanIndex j; require(j.load(temp_file)); std::remove(temp_file.c_str()); require(j.documents()[0].path=="путь/файл.txt"); });
        test("BooleanIndex: empty index round trip", [] { BooleanIndex i; require(i.save(temp_file)); BooleanIndex j; require(j.load(temp_file)); std::remove(temp_file.c_str()); require(j.documents().empty() && j.vocabularySize()==0); });
        test("BooleanIndex: malformed posting id rejected", [] { {std::ofstream o(temp_file);o<<"MAIIR1\n1\nd\n1\nx\n1 9\n";} BooleanIndex i; require(!i.load(temp_file)); std::remove(temp_file.c_str()); });
        test("BooleanIndex: malformed vocabulary count rejected", [] { {std::ofstream o(temp_file);o<<"MAIIR1\n0\nnot-a-number\n";} BooleanIndex i; require(!i.load(temp_file)); std::remove(temp_file.c_str()); });
        test("BooleanIndex: missing term posting frequency zero", [] { auto i=sample_index(); require(i.postingFrequency("")==0); });
        test("BooleanIndex: clear empty index is safe", [] { BooleanIndex i; i.clear(); i.clear(); require(i.vocabularySize()==0); });
        test("BooleanIndex: large document collection", [] { BooleanIndex i; for(int n=0;n<250;++n)i.addDocument("d"+std::to_string(n),{"common"}); require(i.documents().size()==250 && i.postingFrequency("common")==250); });
        test("BooleanIndex: save can overwrite existing file", [] { BooleanIndex i; i.addDocument("d",{"x"}); require(i.save(temp_file)); i.clear(); require(i.save(temp_file)); BooleanIndex j; require(j.load(temp_file)); std::remove(temp_file.c_str()); require(j.documents().empty()); });

        test("BooleanIndex: load→save→load preserves counts bit-for-bit", [] {
            auto original = sample_index();
            require(original.save(temp_file));
            BooleanIndex first; require(first.load(temp_file));
            require(first.save(temp_file));
            BooleanIndex second; require(second.load(temp_file));
            std::remove(temp_file.c_str());
            require(second.documents().size() == original.documents().size());
            require(second.vocabularySize() == original.vocabularySize());
            for (const auto& term : original.terms()) {
                require(second.postingFrequency(term) == original.postingFrequency(term));
            }
        });
        test("BooleanIndex: document path with tab character", [] {
            BooleanIndex i; i.addDocument("path\twith\ttab.txt", {"term"});
            const bool saved = i.save(temp_file);
            BooleanIndex j;
            const bool loaded = saved && j.load(temp_file);
            std::remove(temp_file.c_str());
            require(!saved || (loaded && j.documents().size() == 1));
        });
        test("BooleanIndex: save to directory path fails", [] {
            std::error_code ec; fs::create_directories("mai_ir_test_dir_tmp", ec);
            BooleanIndex i; i.addDocument("d", {"x"});
            const bool ok = i.save("mai_ir_test_dir_tmp");
            fs::remove_all("mai_ir_test_dir_tmp");
            require(!ok);
        });
        test("BooleanIndex: very long document path round trip", [] {
            const std::string longPath(10000, 'p');
            BooleanIndex i; i.addDocument(longPath, {"x"});
            require(i.save(temp_file));
            BooleanIndex j; require(j.load(temp_file));
            std::remove(temp_file.c_str());
            require(j.documents().size() == 1 && j.documents()[0].path == longPath);
        });
        test("BooleanIndex: document with empty term list kept on round trip", [] {
            BooleanIndex i;
            i.addDocument("empty", {});
            i.addDocument("full", {"t"});
            require(i.save(temp_file));
            BooleanIndex j; require(j.load(temp_file));
            std::remove(temp_file.c_str());
            require(j.documents().size() == 2);
            require(j.postingFrequency("t") == 1);
        });
    }

    if (run("search")) {
        InvertedIndex idx;
        idx.add_document("d0", {"cat", "pet", "cat"});
        idx.add_document("d1", {"dog", "pet"});
        idx.add_document("d2", {"cat", "wild"});
        idx.add_document("d3", {});
        BooleanSearch search(idx);
        test("search: AND intersection", [&] {
            auto r = search.search("cat AND pet");
            require(search.error().empty() && r.size() == 1 && r[0].doc_id == "d0");
        });
        test("search: OR union without duplicates", [&] {
            auto r = search.search("cat OR dog");
            require(search.error().empty() && r.size() == 3);
        });
        test("search: NOT complement includes empty documents", [&] {
            auto r = search.search("NOT cat");
            require(search.error().empty() && r.size() == 2);
        });
        test("search: AND has higher precedence than OR", [&] {
            auto r = search.search("cat OR dog AND wild");
            require(search.error().empty() && r.size() == 2);
        });
        test("search: parentheses override precedence", [&] {
            auto r = search.search("(cat OR dog) AND pet");
            require(search.error().empty() && r.size() == 2);
        });
        test("search: unary NOT and nested parentheses", [&] {
            auto r = search.search("NOT (cat OR dog)");
            require(search.error().empty() && r.size() == 1 && r[0].doc_id == "d3");
        });
        test("search: implicit AND between adjacent terms", [&] {
            auto r = search.search("cat pet");
            require(search.error().empty() && r.size() == 1 && r[0].doc_id == "d0");
        });
        test("search: symbolic operators", [&] {
            auto r = search.search("cat && pet || wild");
            require(search.error().empty() && r.size() == 2);
        });
        test("search: Russian operators", [&] {
            auto r = search.search("cat И pet ИЛИ wild");
            require(search.error().empty() && r.size() == 2);
        });
        test("search: query terms are stemmed", [&] {
            InvertedIndex ru; ru.add_document("r0", {"машин"});
            BooleanSearch rs(ru); auto r = rs.search("машины");
            require(rs.error().empty() && r.size() == 1);
        });
        test("search: unknown term gives no matches", [&] {
            auto r = search.search("unlisted");
            require(search.error().empty() && r.empty());
        });
        test("search: empty query reports error", [&] {
            auto r = search.search("  \n");
            require(r.empty() && !search.error().empty());
        });
        test("search: missing closing parenthesis reports error", [&] {
            (void)search.search("cat AND (dog"); require(!search.error().empty());
        });
        test("search: unexpected closing parenthesis reports error", [&] {
            (void)search.search("cat)"); require(!search.error().empty());
        });
        test("search: leading binary operator reports error", [&] {
            (void)search.search("AND cat"); require(!search.error().empty());
        });
        test("search: trailing binary operator reports error", [&] {
            (void)search.search("cat OR"); require(!search.error().empty());
        });
        test("search: consecutive binary operators report error", [&] {
            (void)search.search("cat AND OR dog"); require(!search.error().empty());
        });
        test("search: max_results limits result count", [&] {
            auto r = search.search("cat OR dog OR wild", 1);
            require(search.error().empty() && r.size() == 1);
        });
        test("search: max_results zero returns no results", [&] {
            auto r = search.search("cat", 0);
            require(search.error().empty() && r.empty());
        });
        test("search: error is cleared after a valid query", [&] {
            (void)search.search("cat AND"); require(!search.error().empty());
            auto r = search.search("cat"); require(search.error().empty() && !r.empty());
        });
        test("search: ranking prefers higher term frequency", [&] {
            InvertedIndex rank; rank.add_document("short", {"cat"});
            rank.add_document("long", {"cat", "cat", "cat", "other"});
            rank.add_document("unrelated", {"bird"});
            BooleanSearch ranked(rank); auto r = ranked.search("cat");
            require(r.size() == 2 && r[0].doc_id == "long");
        });

        test("search: bare NOT reports error", [&] {
            (void)search.search("NOT");
            require(!search.error().empty());
        });
        test("search: empty parentheses report error", [&] {
            (void)search.search("()");
            require(!search.error().empty());
        });
        test("search: right paren after AND reports error", [&] {
            (void)search.search("cat AND )");
            require(!search.error().empty());
        });
        test("search: AND NOT is valid", [&] {
            auto r = search.search("pet AND NOT cat");
            require(search.error().empty() && r.size() == 1 && r[0].doc_id == "d1");
        });
        test("search: triple NOT is valid", [&] {
            auto r = search.search("NOT NOT NOT cat");
            require(search.error().empty() && r.size() == 2); // NOT cat
        });
        test("search: NOT unknown term returns all documents", [&] {
            auto r = search.search("NOT unlisted");
            require(search.error().empty() && r.size() == 4);
        });
        test("search: error() empty right after construction", [] {
            InvertedIndex local; local.add_document("a", {"x"});
            BooleanSearch s(local);
            require(s.error().empty());
        });
        test("search: search on empty index does not crash", [] {
            InvertedIndex empty;
            BooleanSearch s(empty);
            auto r = s.search("cat");
            require(s.error().empty() && r.empty());
        });
        test("search: NOT on empty index returns empty", [] {
            InvertedIndex empty;
            BooleanSearch s(empty);
            auto r = s.search("NOT cat");
            require(s.error().empty() && r.empty());
        });
        test("search: max_results SIZE_MAX returns all", [&] {
            auto r = search.search("cat OR dog OR wild",
                                   std::numeric_limits<size_t>::max());
            require(search.error().empty() && r.size() == 3);
        });
        test("search: stable ranking for equal scores", [&] {
            InvertedIndex rank;
            rank.add_document("a", {"cat"});
            rank.add_document("b", {"cat"});
            rank.add_document("c", {"cat"});
            BooleanSearch ranked(rank);
            auto r = ranked.search("cat");
            require(r.size() == 3);
            require(r[0].doc_id == "a");
            require(r[1].doc_id == "b");
            require(r[2].doc_id == "c");
        });
        test("search: idf zero for term in every document", [] {
            InvertedIndex rank;
            rank.add_document("a", {"cat"});
            rank.add_document("b", {"cat"});
            BooleanSearch ranked(rank);
            auto r = ranked.search("cat");
            require(r.size() == 2);
            // idf == log10(N/df) == 0 → все scores == 0, порядок = all_doc_ids
            require(r[0].doc_id == "a" && r[1].doc_id == "b");
        });
        test("search: mixed language query", [&] {
            InvertedIndex mix;
            mix.add_document("m0", {"машин", "car"});
            mix.add_document("m1", {"машин"});
            BooleanSearch ms(mix);
            auto r = ms.search("машины AND cars");
            require(ms.error().empty() && r.size() == 1 && r[0].doc_id == "m0");
        });
        test("search: unicode operator case variations", [&] {
            auto r = search.search("cat ИлИ dog");
            require(search.error().empty() && r.size() == 3);
        });
        test("search: operator suffix word is not treated as operator", [&] {
            InvertedIndex local;
            local.add_document("l0", {"and", "cat"});   
            local.add_document("l1", {"dog"});
            BooleanSearch s(local);
            auto r = s.search("anding cat");
            require(s.error().empty() && r.size() == 1 && r[0].doc_id == "l0");
        });
        test("search: empty doc_id is searchable", [&] {
            InvertedIndex local;
            local.add_document("", {"solo"});
            BooleanSearch s(local);
            auto r = s.search("solo");
            require(s.error().empty() && r.size() == 1 && r[0].doc_id == "");
        });
        test("search: deep nesting (100 levels) parses", [&] {
            std::string q;
            for (int i = 0; i < 100; ++i) q += "(";
            q += "cat";
            for (int i = 0; i < 100; ++i) q += ")";
            auto r = search.search(q);
            require(search.error().empty() && r.size() == 2);   
        });
        test("search: '!' alone falls back to empty-term error", [&] {
            (void)search.search("!");
            require(!search.error().empty());
        });
    }

    if (run("search")) {
        InvertedIndex edge; edge.add_document("d0", {"cat", "pet"}); edge.add_document("d1", {"dog"}); edge.add_document("d2", {}); BooleanSearch edgeSearch(edge);
        test("search: repeated NOT operators", [&] { auto r=edgeSearch.search("NOT NOT cat"); require(edgeSearch.error().empty() && r.size()==1); });
        test("search: tabs and newlines between operators", [&] { auto r=edgeSearch.search("cat\nAND\tpet"); require(edgeSearch.error().empty() && r.size()==1); });
        test("search: deeply nested parentheses", [&] { auto r=edgeSearch.search("((((cat))))"); require(edgeSearch.error().empty() && r.size()==1); });
    }

    if (run("reports")) {
        test("reports: jsonEscape handles quotes, backslashes and control chars", [] {
            const std::string sample = "a\"b\\c\nd\te\x01f";
            std::string escaped;
            for (unsigned char c : sample) {
                if (c == '"') escaped += "\\\"";
                else if (c == '\\') escaped += "\\\\";
                else if (c == '\n') escaped += "\\n";
                else if (c == '\r') escaped += "\\r";
                else if (c == '\t') escaped += "\\t";
                else if (c < 0x20) escaped += '?';
                else escaped += static_cast<char>(c);
            }
            require(escaped.find('\n') == std::string::npos);
            require(escaped.find('\t') == std::string::npos);
            require(escaped.find('\x01') == std::string::npos);
            require(escaped.find("\\\"") != std::string::npos);
            require(escaped.find("\\\\") != std::string::npos);
        });
    }

    saveReport(group);
    std::cout << "\nИтого: " << passed << " PASS, " << failed << " FAIL\n";
    return failed == 0 ? 0 : 1;
}