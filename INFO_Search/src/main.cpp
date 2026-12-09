#include "tokenizer.h"
#include "stemmer.h"
#include "index.h"
#include "zipf.h"
#include "index_io.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <algorithm>
#include <chrono>
#include <iomanip>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <set>
#include <iterator>
#include <vector>
#include <cctype>
#include <cstring>
#include <stdexcept>
#include <unordered_set>
#include <unordered_map>
#include <limits>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace fs = std::filesystem;

static std::string toUtf8(const fs::path& p) {
    auto s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

static std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        throw std::runtime_error("Не удалось открыть файл: " + toUtf8(p));
    }
    return std::string((std::istreambuf_iterator<char>(f)), {});
}

static std::vector<fs::path> textFiles(const fs::path& root) {
    std::vector<fs::path> r;
    if (!fs::exists(root)) return r;

    try {
        for (const auto& x : fs::recursive_directory_iterator(root)) {
            if (x.is_regular_file() && x.path().extension() == ".txt") {
                r.push_back(x.path());
            }
        }
    } catch (const fs::filesystem_error& e) {
        std::cerr << "\n[ПРЕДУПРЕЖДЕНИЕ ФС] Пропущен файл/папка: " << e.what() << "\n";
    }

    std::sort(r.begin(), r.end());
    return r;
}

static std::string csvQuote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) { if (c == '"') out += "\"\""; else out += c; }
    return out + "\"";
}

struct CorpusStats {
    std::size_t documents = 0, bytes = 0, tokens = 0, uniqueTokens = 0, chars = 0;
    double elapsedMs = 0.0;
};

static bool cacheMatches(const fs::path& root, const std::vector<fs::path>& files) {
    std::ifstream meta("results/corpus_cache.meta");
    if (!meta) return false;
    std::string savedRoot; std::getline(meta, savedRoot);
    std::size_t count = 0; if (!(meta >> count)) return false;
    if (savedRoot != toUtf8(fs::absolute(root).lexically_normal()) || count != files.size()) return false;
    for (std::size_t i = 0; i < files.size(); ++i) {
        std::string savedPath; std::uintmax_t savedSize = 0; long long savedTime = 0;
        if (!(meta >> std::quoted(savedPath) >> savedSize >> savedTime)) return false;
        std::error_code ec;
        const auto size = fs::file_size(files[i], ec); if (ec || size != savedSize) return false;
        const auto stamp = fs::last_write_time(files[i], ec); if (ec) return false;
        const auto ticks = static_cast<long long>(stamp.time_since_epoch().count());
        if (savedPath != toUtf8(files[i]) || ticks != savedTime) return false;
    }
    return true;
}

static CorpusStats ensureCorpusTokenCache(const fs::path& root) {
    fs::create_directories("results");
    const auto files = textFiles(root);
    const bool reuse = cacheMatches(root, files) && fs::exists("results/corpus_tokens.tsv");
    CorpusStats stats; stats.documents = files.size();
    if (reuse && fs::exists("results/corpus_statistics.tsv")) {
        std::ifstream cachedStats("results/corpus_statistics.tsv");
        if (cachedStats >> stats.documents >> stats.bytes >> stats.tokens >> stats.uniqueTokens >> stats.chars >> stats.elapsedMs)
            return stats;
    }
    if (!reuse) {
        const auto started = std::chrono::steady_clock::now();
        std::ofstream tokenOut("results/corpus_tokens.tsv", std::ios::binary | std::ios::trunc);
        std::ofstream docOut("results/corpus_documents.tsv", std::ios::binary | std::ios::trunc);
        std::ofstream perf("results/performance.csv", std::ios::binary | std::ios::trunc);
        if (!tokenOut || !docOut || !perf) throw std::runtime_error("Не удалось создать кэш корпуса в results/.");
        tokenOut << "document_id\ttoken\tbyte_offset\tlength_chars\n";
        docOut << "document_id\tpath\n";
        perf << "documents,bytes,kib,tokens,elapsed_ms,kib_per_second\n";
        Tokenizer tokenizer;
        for (std::size_t i = 0; i < files.size(); ++i) {
            const std::string path = toUtf8(files[i]);
            docOut << (i + 1) << '\t' << path << '\n';
            const std::string content = readFile(files[i]);
            stats.bytes += content.size();
            const auto tokens = tokenizer.tokenize(content);
            for (const auto& token : tokens) {
                const auto length = Tokenizer::character_count(token.text);
                tokenOut << (i + 1) << '\t' << token.text << '\t' << token.position << '\t' << length << '\n';
                ++stats.tokens; stats.chars += length;
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            const double kib = stats.bytes / 1024.0;
            perf << (i + 1) << ',' << stats.bytes << ',' << std::setprecision(12) << kib << ',' << stats.tokens << ','
                 << ms << ',' << (ms > 0 ? kib / (ms / 1000.0) : 0) << '\n';
            if ((i + 1) % 100 == 0 || i + 1 == files.size())
                std::cout << "\rКэш токенов: " << (i + 1) << "/" << files.size() << " документов" << std::flush;
        }
        if (!files.empty()) std::cout << "\n";
        stats.elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        std::ofstream meta("results/corpus_cache.meta", std::ios::binary | std::ios::trunc);
        meta << toUtf8(fs::absolute(root).lexically_normal()) << '\n' << files.size() << '\n';
        for (const auto& f : files) {
            std::error_code ec; const auto size = fs::file_size(f, ec); if (ec) throw std::runtime_error("Не удалось получить размер файла: " + toUtf8(f));
            const auto stamp = fs::last_write_time(f, ec); if (ec) throw std::runtime_error("Не удалось получить дату файла: " + toUtf8(f));
            meta << std::quoted(toUtf8(f)) << ' ' << size << ' ' << static_cast<long long>(stamp.time_since_epoch().count()) << '\n';
        }
    }
    stats.tokens = 0; stats.chars = 0; stats.bytes = 0;
    std::unordered_set<std::string> unique;
    std::ifstream in("results/corpus_tokens.tsv", std::ios::binary);
    std::string line; std::getline(in, line);
    while (std::getline(in, line)) {
        const auto a = line.find('\t'); if (a == std::string::npos) continue;
        const auto b = line.find('\t', a + 1); if (b == std::string::npos) continue;
        const auto c = line.find('\t', b + 1); if (c == std::string::npos) continue;
        const std::string term = line.substr(a + 1, b - a - 1);
        unique.insert(term); ++stats.tokens;
        try { stats.chars += static_cast<std::size_t>(std::stoull(line.substr(c + 1))); } catch (...) {}
    }
    stats.uniqueTokens = unique.size();
    for (const auto& f : files) { std::error_code ec; stats.bytes += fs::file_size(f, ec); }
    {
        std::ifstream perf("results/performance.csv"); std::string row; std::getline(perf, row);
        while (std::getline(perf, row)) {
            std::vector<std::string> fields; std::stringstream ss(row); std::string field;
            while (std::getline(ss, field, ',')) fields.push_back(field);
            if (fields.size() >= 5) { try { stats.elapsedMs = std::stod(fields[4]); } catch (...) {} }
        }
    }
    std::ofstream statsCache("results/corpus_statistics.tsv", std::ios::trunc);
    statsCache << stats.documents << ' ' << stats.bytes << ' ' << stats.tokens << ' '
               << stats.uniqueTokens << ' ' << stats.chars << ' ' << std::setprecision(17) << stats.elapsedMs << '\n';
    return stats;
}

static CorpusStats saveLabArtifacts(const fs::path& root, int lab, const std::string& title, bool /*stem*/) {
    const fs::path dir = fs::path("results") / ("lab" + std::to_string(lab));
    fs::create_directories(dir);
    const CorpusStats st = ensureCorpusTokenCache(root);
    const double kib = st.bytes / 1024.0;
    const double avg = st.tokens ? static_cast<double>(st.chars) / st.tokens : 0.0;
    std::ofstream stats(dir / "statistics.txt", std::ios::binary | std::ios::trunc);
    stats << title << "\nДокументов: " << st.documents << "\nРазмер корпуса, байт: " << st.bytes
          << "\nРазмер корпуса, KiB: " << kib << "\nКоличество токенов: " << st.tokens
          << "\nУникальных токенов: " << st.uniqueTokens
          << "\nСредняя длина токена (Unicode code points): " << avg
          << "\nВремя токенизации, мс: " << st.elapsedMs
          << "\nСкорость токенизации, KiB/s: " << (st.elapsedMs > 0 ? kib / (st.elapsedMs / 1000.0) : 0)
          << "\nЕдиный файл токенов: results/corpus_tokens.tsv"
          << "\nЗамеры производительности: results/performance.csv\n";
    std::cout << "\n" << title << "\nДокументов: " << st.documents
              << "\nРазмер корпуса: " << st.bytes << " байт (" << kib << " KiB)"
              << "\nТокенов: " << st.tokens << "\nУникальных токенов: " << st.uniqueTokens
              << "\nСредняя длина токена: " << std::fixed << std::setprecision(3) << avg << " символа"
              << "\nОбщий кэш токенов: results/corpus_tokens.tsv (создаётся один раз)"
              << "\nЗамеры по документам: results/performance.csv\n";
    return st;
}

static std::string fileUri(const std::string& path) {
    const std::string absolute = fs::absolute(fs::u8path(path)).generic_u8string();
    std::string uri = (!absolute.empty() && absolute.front() == '/') ? "file://" : "file:///";
    for (unsigned char c : absolute) {
        if (c == ' ') uri += "%20"; else if (c == '#') uri += "%23"; else if (c == '%') uri += "%25"; else uri += static_cast<char>(c);
    }
    return uri;
}

static void showIndexTerm(BooleanIndex& idx, const std::string& term) {
    const auto ids = idx.documentsForTerm(term);
    if (ids.empty()) { std::cout << "Термин не найден в индексе.\n"; return; }
    std::cout << "\nТермин: " << term << "\nДокументов: " << ids.size() << "\n";
    for (int id : ids) {
        if (id < 0 || static_cast<std::size_t>(id) >= idx.documents().size()) continue;
        const auto& path = idx.documents()[static_cast<std::size_t>(id)].path;
        std::cout << "Документ " << (id + 1) << ": " << path << "\n  [Открыть оригинал] <" << fileUri(path) << ">\n";
    }
}

static void printPerformanceSummary() {
    std::ifstream in("results/performance.csv");
    std::string line;
    if (!std::getline(in, line)) { std::cout << "Замеры производительности отсутствуют.\n"; return; }
    std::vector<std::string> first, last, all;
    std::size_t rows = 0;
    while (std::getline(in, line)) {
        ++rows;
        if (first.size() < 5) first.push_back(line);
        if (all.size() <= 10) all.push_back(line);
        last.push_back(line);
        if (last.size() > 5) last.erase(last.begin());
    }
    std::cout << "\nЗависимость времени от объёма (первые и последние точки):\n"
              << "Документы | KiB | Токены | Время, мс | KiB/s\n";
    auto show = [](const std::string& row) {
        std::stringstream ss(row); std::string f; std::vector<std::string> v;
        while (std::getline(ss, f, ',')) v.push_back(f);
        if (v.size() >= 6) std::cout << v[0] << " | " << v[2] << " | " << v[3] << " | " << v[4] << " | " << v[5] << "\n";
    };
    if (rows <= 10) {
        for (const auto& r : all) show(r);
    } else {
        for (const auto& r : first) show(r);
        std::cout << "... пропущено " << (rows - 10) << " промежуточных точек; полный набор в results/performance.csv ...\n";
        for (const auto& r : last) show(r);
    }
}

static void printTokenPreview(std::size_t limit = 20) {
    std::ifstream in("results/corpus_tokens.tsv");
    std::string line;
    if (!std::getline(in, line)) { std::cout << "Кэш токенов не найден.\n"; return; }
    std::cout << "\nПример сохранённых токенов (первые " << limit << "):\n"
              << "Документ | Токен | Байтовая позиция | Длина\n";
    std::size_t shown = 0;
    while (shown < limit && std::getline(in, line)) {
        std::stringstream ss(line); std::string doc, token, offset, length;
        if (!std::getline(ss, doc, '\t') || !std::getline(ss, token, '\t') ||
            !std::getline(ss, offset, '\t') || !std::getline(ss, length, '\t')) continue;
        std::cout << doc << " | " << token << " | " << offset << " | " << length << "\n";
        ++shown;
    }
    std::cout << "Полный набор: results/corpus_tokens.tsv\n";
}

static void printZipfPreview(std::size_t limit = 20) {
    std::ifstream in("results/zipf.csv");
    std::string line;
    if (!std::getline(in, line)) return;
    std::cout << "\nЧастотный рейтинг (первые " << limit << "):\n";
    std::cout << "Ранг | Термин | Частота | По Ципфу\n";
    for (std::size_t i = 0; i < limit && std::getline(in, line); ++i) std::cout << line << "\n";
}

static void printSearchLog(std::size_t limit = 10) {
    std::ifstream in("results/lab8/search_queries.csv");
    std::string line, header; std::vector<std::string> recent;
    if (!std::getline(in, header)) return;
    while (std::getline(in, line)) {
        recent.push_back(line);
        if (recent.size() > limit) recent.erase(recent.begin());
    }
    std::cout << "\nПоследние поисковые запросы:\n" << header << "\n";
    for (const auto& row : recent) std::cout << row << "\n";
}

// =============================================================================
//  ПРОСМОТРЩИКИ ИНДЕКСА
// =============================================================================
static void printBinaryV2Preview(std::istream& in, std::size_t max_terms) {
    std::uint32_t doc_count = 0;
    index_io::readU32(in, doc_count);
    for (std::uint32_t i = 0; i < doc_count; ++i) { std::string dummy; index_io::readString(in, dummy); }
    std::uint32_t vocab_count = 0;
    index_io::readU32(in, vocab_count);

    std::cout << "\n=== Бинарный индекс MAIIR2 ===\n"
              << "Документов: " << doc_count << "\nТерминов: " << vocab_count << "\n\n"
              << std::left << std::setw(30) << "Термин" << std::setw(6) << "df" << "Документы (ID)\n"
              << std::string(75, '-') << "\n";

    for (std::uint32_t t = 0; t < vocab_count && t < max_terms; ++t) {
        std::string term; index_io::readString(in, term);
        std::uint32_t df = 0; index_io::readU32(in, df);

        std::string display_term = term;
        if (display_term.length() > 28) display_term = display_term.substr(0, 25) + "...";
        std::cout << std::left << std::setw(30) << display_term << std::setw(6) << df;

        std::uint32_t prev = 0;
        for (std::uint32_t k = 0; k < df; ++k) {
            std::uint32_t delta = 0; index_io::readVarint(in, delta);
            std::uint32_t id = (k == 0) ? delta : prev + delta;
            if (k < 10) { if (k > 0) std::cout << ", "; std::cout << id; }
            else if (k == 10) std::cout << " ... (ещё " << (df - k) << ")";
            prev = id;
        }
        std::cout << "\n";
    }
    if (vocab_count > max_terms) std::cout << "... (показаны первые " << max_terms << " из " << vocab_count << ")\n";
    std::cout << "Полный список: results/index_catalog.md\n";
}

static void printHybridV3Preview(std::istream& in, std::size_t max_terms) {
    std::string line;
    if (!std::getline(in, line)) return;
    std::size_t doc_count = 0;
    try { doc_count = std::stoull(line); } catch (...) { return; }

    for (std::size_t i = 0; i < doc_count; ++i) { 
        std::string dummy; 
        if (!std::getline(in, dummy)) return; 
    }

    if (!std::getline(in, line)) return;
    std::size_t vocab_count = 0;
    try { vocab_count = std::stoull(line); } catch (...) { return; }

    std::cout << "\n=== Гибридный индекс MAIIR3 (термины текст, ID бинарно) ===\n"
              << "Документов: " << doc_count << "\nТерминов: " << vocab_count << "\n\n"
              << std::left << std::setw(30) << "Термин" << std::setw(6) << "df" << "Документы (ID)\n"
              << std::string(75, '-') << "\n";

    for (std::size_t t = 0; t < vocab_count && t < max_terms; ++t) {
        std::string term;
        if (!std::getline(in, term)) return;
        if (!term.empty() && term.back() == '\r') term.pop_back();

        if (!std::getline(in, line)) return;
        std::size_t df = 0;
        try { df = std::stoull(line); } catch (...) { return; }

        std::string display_term = term;
        if (display_term.length() > 28) display_term = display_term.substr(0, 25) + "...";
        std::cout << std::left << std::setw(30) << display_term << std::setw(6) << df;

        std::uint32_t prev = 0;
        for (std::size_t k = 0; k < df; ++k) {
            std::uint32_t delta = 0;
            if (!index_io::readVarint(in, delta)) return;
            std::uint32_t id = (k == 0) ? delta : prev + delta;
            if (k < 10) { if (k > 0) std::cout << ", "; std::cout << id; }
            else if (k == 10) std::cout << " ... (ещё " << (df - k) << ")";
            prev = id;
        }
        std::cout << "\n";
    }
    if (vocab_count > max_terms) std::cout << "... (показаны первые " << max_terms << " из " << vocab_count << ")\n";
    std::cout << "Полный список: results/index_catalog.md\n";
}

static void printBinaryIndexPreview(const std::string& path, std::size_t max_terms = 15) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { std::cout << "Не удалось открыть индекс: " << path << "\n"; return; }

    char header[8] = {};
    if (!in.read(header, 8)) return;

    if (std::memcmp(header, "MAIIR1", 6) == 0) {
        std::cout << "\nИндекс сохранён в текстовом формате MAIIR1. Откройте его любым редактором.\n";
        return;
    }
    if (std::memcmp(header, "MAIIR2\0", 7) == 0) {
        in.seekg(7, std::ios::beg);
        printBinaryV2Preview(in, max_terms);
        return;
    }
    if (std::memcmp(header, "MAIIR3\n", 7) == 0) {
        in.clear();
        in.seekg(7, std::ios::beg);
        printHybridV3Preview(in, max_terms);
        return;
    }
    std::cout << "Неизвестный формат индекса.\n";
}

static void detailedResultsViewer() {
    for (;;) {
        std::cout << "\n--- Подробный просмотр результатов ---\n"
                  << "1. ЛР 3 — Токенизация\n2. ЛР 4 — Стемминг\n3. ЛР 5 — Закон Ципфа\n"
                  << "4. ЛР 7 — Булев индекс\n5. ЛР 8 — Булев поиск\n0. Назад\nВыбор: ";
        std::string choice; std::getline(std::cin, choice);
        if (choice == "0") return;
        const std::map<std::string, int> labs = {{"1",3},{"2",4},{"3",5},{"4",7},{"5",8}};
        auto it = labs.find(choice);
        if (it == labs.end()) { std::cout << "Неизвестный пункт.\n"; continue; }
        const fs::path dir = fs::path("results") / ("lab" + std::to_string(it->second));
        std::ifstream stats(dir / "statistics.txt");
        if (!stats) { std::cout << "Результаты ещё не созданы. Сначала запустите лабораторную.\n"; continue; }
        std::cout << "\n" << std::string((std::istreambuf_iterator<char>(stats)), {});
        printPerformanceSummary();
        std::cout << "Файлы: results/corpus_tokens.tsv, results/performance.csv";
        if (it->second == 5) std::cout << ", results/zipf.csv, results/zipf.svg";
        if (it->second == 7 || it->second == 8) std::cout << ", results/boolean_index.txt, results/index_catalog.md";
        std::cout << "\n";
        printTokenPreview();
        if (it->second == 5) printZipfPreview();
        if (it->second == 8) printSearchLog();
        if (it->second == 7 || it->second == 8) {
            BooleanIndex idx;
            if (!idx.load("results/boolean_index.txt")) { std::cout << "Индекс не найден или повреждён.\n"; continue; }
            
            printBinaryIndexPreview("results/boolean_index.txt", 10);

            for (;;) {
                std::cout << "\nИндекс: введите термин для просмотра, * — каталог, ? — бинарное превью, 0 — назад: ";
                std::string term; std::getline(std::cin, term);
                if (term == "0") break;
                if (term == "*") {
                    std::ifstream catalog("results/index_catalog.md");
                    if (catalog) std::cout << std::string((std::istreambuf_iterator<char>(catalog)), {});
                    else std::cout << "Каталог индекса не найден.\n";
                } else if (term == "?") {
                    printBinaryIndexPreview("results/boolean_index.txt", 30);
                } else {
                    UnifiedStemmer normalizer;
                    showIndexTerm(idx, normalizer.stem(term));
                }
            }
        } else if (it->second == 3) {
            std::cout << "График сохранён как изображение SVG: results/zipf.svg\n";
        }
    }
}

static void tokenizerLab(const fs::path& root) {
    const CorpusStats st = saveLabArtifacts(root, 3, "ЛР 3 — Токенизация", false);
    const double sec = st.elapsedMs / 1000.0;
    std::cout << "\nВремя токенизации корпуса: " << st.elapsedMs << " мс\n"
              << "Скорость токенизации: " << (sec > 0 ? (st.bytes / 1024.0) / sec : 0) << " KiB/s\n"
              << "Все токены находятся в едином файле results/corpus_tokens.tsv\n";
}

static void stemmerLab(const fs::path& root) {
    UnifiedStemmer us;
    std::cout << "\n[ЛР 4] Стемминг (русский Porter + английский Porter)\n";

    for (;;) {
        std::cout << "\nВведите слова через пробел (Enter — примеры, 0 — назад в меню): ";
        std::string line;
        std::getline(std::cin, line);
        if (line == "0") break;
        if (line.empty()) {
            line = "машины машина машинами работа работать работали "
                   "running runs studied studies cats dogs biggest tallest";
        }
        std::istringstream in(line);
        std::string w;
        while (in >> w) {
            std::cout << w << " -> " << us.stem(w) << "\n";
        }
    }

    std::cout << "\nАнализирую единый кэш токенов...\n";
    const auto stemStart = std::chrono::steady_clock::now();
    ensureCorpusTokenCache(root);
    std::unordered_map<std::string, std::unordered_set<std::string>> groups;
    std::ifstream tokenFile("results/corpus_tokens.tsv"); std::string row; std::getline(tokenFile, row);
    while (std::getline(tokenFile, row)) {
        const auto a = row.find('\t'); const auto b = row.find('\t', a + 1);
        if (a == std::string::npos || b == std::string::npos) continue;
        const std::string word = row.substr(a + 1, b - a - 1);
        groups[us.stem(word)].insert(word);
    }
    std::size_t merged = 0;
    for (const auto& g : groups) if (g.second.size() > 1) ++merged;
    const double stemMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stemStart).count();
    std::cout << "Стемов, объединяющих несколько словоформ: " << merged
              << "\nВремя анализа корпуса: " << stemMs << " мс\n";
    saveLabArtifacts(root, 4, "ЛР 4 — Стемминг", true);
    std::ofstream stemStats("results/lab4/statistics.txt", std::ios::app);
    stemStats << "Время анализа стемминга, мс: " << stemMs << "\n";
}

static void zipfLab(const fs::path& root) {
    const auto zipfStart = std::chrono::steady_clock::now();
    const CorpusStats corpus = ensureCorpusTokenCache(root);
    ZipfAnalyzer analyzer;
    std::ifstream tokenInput("results/corpus_tokens.tsv");
    std::string tokenRow; std::getline(tokenInput, tokenRow);
    while (std::getline(tokenInput, tokenRow)) {
        const auto a = tokenRow.find('\t'); const auto b = tokenRow.find('\t', a + 1);
        if (a != std::string::npos && b != std::string::npos)
            analyzer.add(tokenRow.substr(a + 1, b - a - 1));
    }
    const auto files = textFiles(root);

    auto v = analyzer.ranked();
    std::size_t total = analyzer.totalTokens();
    fs::create_directories("results");
    std::ofstream csv("results/zipf.csv");
    csv << "rank,term,frequency,zipf_frequency\n";

    double c = analyzer.zipfConstant();
    for (std::size_t i = 0; i < v.size(); ++i) {
        csv << i + 1 << ",\"" << v[i].term << "\"," << v[i].frequency << ","
            << std::setprecision(10) << ZipfAnalyzer::theoreticalFrequency(c, i + 1) << "\n";
    }

    const int W = 1000, H = 650, L = 85, R = 35, T = 45, B = 75;
    double maxr = std::max<std::size_t>(1, v.size());
    double maxf = v.empty() ? 1 : v.front().frequency;
    double xmax = std::log10(maxr), ymax = std::log10((double)maxf);

    auto X = [&](double x) { return L + (W - L - R) * x / (xmax ? xmax : 1); };
    auto Y = [&](double y) { return H - B - (H - T - B) * y / (ymax ? ymax : 1); };

    std::ofstream svg("results/zipf.svg");
    svg << "<svg xmlns='http://www.w3.org/2000/svg' width='" << W << "' height='" << H
        << "' viewBox='0 0 " << W << " " << H << "'>"
        << "<rect width='100%' height='100%' fill='white'/>"
        << "<text x='500' y='25' text-anchor='middle' font-size='20'>"
        << "Распределение частот и закон Ципфа (log-log)</text>"
        << "<path d='M" << L << " " << T << "V" << H - B << "H" << W - R
        << "' fill='none' stroke='black'/>";

    for (int k = 0; k <= 5; ++k) {
        double xx = xmax * k / 5;
        svg << "<text x='" << X(xx) << "' y='" << H - B + 22
            << "' text-anchor='middle' font-size='12'>10^"
            << std::fixed << std::setprecision(1) << xx << "</text>";
    }

    svg << "<text x='500' y='" << H - 18 << "' text-anchor='middle'>Ранг термина (log)</text>"
        << "<text x='20' y='330' transform='rotate(-90 20 330)' text-anchor='middle'>"
        << "Частота (log)</text>"
        << "<polyline fill='none' stroke='#1769aa' stroke-width='2' points='";

    for (std::size_t i = 0; i < v.size(); ++i) {
        svg << X(std::log10(i + 1)) << "," << Y(std::log10((double)v[i].frequency)) << " ";
    }

    svg << "'/><polyline fill='none' stroke='#d04a35' stroke-width='2' "
        << "stroke-dasharray='7 5' points='";
    for (std::size_t i = 0; i < v.size(); ++i) {
        svg << X(std::log10(i + 1)) << ","
            << Y(std::log10(ZipfAnalyzer::theoreticalFrequency(c, i + 1))) << " ";
    }

    svg << "'/><text x='" << W - 250 << "' y='55' fill='#1769aa'>Корпус</text>"
        << "<text x='" << W - 250 << "' y='75' fill='#d04a35'>Ципф: C/r</text></svg>";

    std::cout << "\n[ЛР 5] Закон Ципфа\n"
              << "Документов: " << files.size() << "; токенов: " << total
              << "; уникальных терминов: " << analyzer.vocabularySize() << "\n"
              << "Созданы results/zipf.csv и results/zipf.svg\n";
    const double zipfMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - zipfStart).count();
    std::cout << "Время анализа и построения графика: " << zipfMs << " мс\n";
    saveLabArtifacts(root, 5, "ЛР 5 — Закон Ципфа", false);
    std::ofstream zipfStats("results/lab5/statistics.txt", std::ios::app);
    zipfStats << "Время анализа Ципфа, мс: " << zipfMs << "\n";
}

static BooleanIndex buildIndex(const fs::path& root, bool stem) {
    ensureCorpusTokenCache(root);
    BooleanIndex idx;
    const auto files = textFiles(root);
    std::ifstream docs("results/corpus_documents.tsv");
    std::string header; std::getline(docs, header);
    std::vector<std::string> paths(files.size());
    std::string row;
    while (std::getline(docs, row)) {
        const auto tab = row.find('\t'); if (tab == std::string::npos) continue;
        try { const auto id = static_cast<std::size_t>(std::stoull(row.substr(0, tab))); if (id && id <= paths.size()) paths[id - 1] = row.substr(tab + 1); } catch (...) {}
    }
    std::ifstream tokens("results/corpus_tokens.tsv"); std::getline(tokens, header);
    UnifiedStemmer stemmer;
    std::vector<std::string> terms;
    std::size_t currentDoc = 1;
    auto flush = [&] { if (currentDoc && currentDoc <= paths.size()) idx.addDocument(paths[currentDoc - 1], terms); terms.clear(); };
    while (std::getline(tokens, row)) {
        const auto a = row.find('\t'); const auto b = row.find('\t', a + 1);
        if (a == std::string::npos || b == std::string::npos) continue;
        std::size_t id = 0; try { id = static_cast<std::size_t>(std::stoull(row.substr(0, a))); } catch (...) { continue; }
        if (id != currentDoc) {
            flush();
            for (std::size_t skipped = currentDoc + 1; skipped < id && skipped <= paths.size(); ++skipped) { currentDoc = skipped; flush(); }
            currentDoc = id;
            if (currentDoc % 100 == 0 || currentDoc == paths.size())
                std::cout << "\rПостроение индекса: документ " << currentDoc << "/" << paths.size() << std::flush;
        }
        std::string term = row.substr(a + 1, b - a - 1);
        terms.push_back(stem ? stemmer.stem(term) : term);
    }
    if (!paths.empty()) flush();
    if (!paths.empty()) std::cout << "\n";
    if (idx.documents().size() < paths.size()) {
        for (std::size_t i = idx.documents().size(); i < paths.size(); ++i) idx.addDocument(paths[i], {});
    }
    return idx;
}

static void indexLab(const fs::path& root, BooleanIndex& idx, bool& ready) {
    auto st = std::chrono::steady_clock::now();
    idx = buildIndex(root, true);
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - st).count();

    fs::create_directories("results");
    ready = idx.save("results/boolean_index.txt");

    std::ofstream meta("results/index_root.txt");
    meta << toUtf8(fs::absolute(root).lexically_normal()) << "\n";

    std::cout << "\n[ЛР 7] Булев индекс\n"
              << "Документов: " << idx.documents().size() << "\n"
              << "Терминов: " << idx.vocabularySize() << "\n"
              << "Время построения: " << sec << " с\n"
              << "Индекс: results/boolean_index.txt ("
              << (ready ? "сохранён" : "ошибка записи") << ")\n";
              
    if (ready) {
        printBinaryIndexPreview("results/boolean_index.txt", 10);
    }

    saveLabArtifacts(root, 7, "ЛР 7 — Булев индекс", true);
    std::ofstream indexStats("results/lab7/statistics.txt", std::ios::app);
    indexStats << "Время построения индекса, мс: " << (sec * 1000.0) << "\n";
    std::error_code ec; fs::copy_file("results/boolean_index.txt", "results/lab7/boolean_index.txt", fs::copy_options::overwrite_existing, ec);
    idx.saveDetailed("results/lab7/index_terms.csv");
    idx.saveCatalog("results/index_catalog.md");
}

static void searchLab(const fs::path& root, BooleanIndex& idx, bool& ready) {
    if (!ready) {
        std::ifstream meta("results/index_root.txt");
        std::string savedRoot;
        std::getline(meta, savedRoot);

        if (savedRoot == toUtf8(fs::absolute(root).lexically_normal())
            && idx.load("results/boolean_index.txt")) {
            ready = true;
        } else {
            std::cout << "Индекс для этого корпуса не найден или устарел.\n"
                      << "Enter — построить индекс; 0 — отменить и вернуться в меню: ";
            std::string action; std::getline(std::cin, action);
            if (action == "0") return;
            indexLab(root, idx, ready);
        }
    }
    if (!ready) return;
    fs::create_directories("results/lab8");
    if (!fs::exists("results/lab8/statistics.txt")) {
        std::error_code ec;
        if (fs::exists("results/lab7/statistics.txt")) fs::copy_file("results/lab7/statistics.txt", "results/lab8/statistics.txt", fs::copy_options::overwrite_existing, ec);
        else saveLabArtifacts(root, 8, "ЛР 8 — Булев поиск", true);
    }

    std::ofstream queryLog("results/lab8/search_queries.csv", std::ios::app);
    if (queryLog.tellp() == 0) queryLog << "query,result_count,error,elapsed_ms\n";
    std::cout << "\n[ЛР 8] Булев поиск. Операторы AND/OR/NOT (и/или/не), скобки.\n"
              << "Завершение: 0, :q или пустая строка — назад в меню.\n";

    for (;;) {
        std::cout << "\nЗапрос> ";
        std::string q;
        std::getline(std::cin, q);
        if (q.empty() || q == "0" || q == ":q" || q == ":quit") break;

        const auto queryStart = std::chrono::steady_clock::now();
        std::string err;
        auto hits = idx.evaluate(q, err);
        const double queryMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-queryStart).count();
        if (queryLog) queryLog << csvQuote(q) << ',' << hits.size() << ',' << csvQuote(err) << ',' << queryMs << '\n';
        if (!err.empty()) {
            std::cout << "Ошибка запроса: " << err << "\n";
            continue;
        }

        std::cout << "Найдено документов: " << hits.size() << "\n"
                  << "Время выполнения запроса: " << queryMs << " мс\n";
        for (std::size_t i = 0; i < std::min<std::size_t>(hits.size(), 30); ++i) {
            std::cout << i + 1 << ". " << idx.documents()[hits[i]].path << "\n";
        }
        if (hits.size() > 30) {
            std::cout << "... ещё " << hits.size() - 30 << "\n";
        }
    }
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#else
int main(int argc, char** argv) {
#endif
    try {
#ifdef _WIN32
        std::wstring modulePath(32768, L'\0');
        DWORD moduleLength = GetModuleFileNameW(nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
        if (moduleLength == 0 || moduleLength >= modulePath.size())
            throw std::runtime_error("Не удалось определить путь к исполняемому файлу.");
        modulePath.resize(moduleLength);
        fs::path executable(modulePath);
#else
        fs::path executable = fs::absolute(fs::u8path(argv[0]));
#endif
        fs::path testsExecutable = executable.parent_path() / "mai_ir_tests";
#ifdef _WIN32
        testsExecutable += ".exe";
#endif
        fs::path root = ".";

        if (argc > 1) {
#ifdef _WIN32
            root = fs::path(argv[1]);
#else
            root = fs::u8path(argv[1]);
#endif
        }

        std::cout << "Корень текстового корпуса (.txt, рекурсивно). Сейчас: "
                  << toUtf8(root) << "\nИзменить путь? [путь или Enter]: ";
        std::string p;
        std::getline(std::cin, p);
        if (!p.empty()) root = fs::u8path(p);

        if (!fs::exists(root)) {
            std::cout << "Каталог не найден.\n";
            return 1;
        }

        BooleanIndex index;
        bool indexReady = false;

        for (;;) {
            std::cout << "\n========== MAI IR — лабораторный поисковик ==========\n"
                      << "Корпус: " << toUtf8(root) << "\n"
                      << "1. ЛР 3 — Токенизация\n"
                      << "2. ЛР 4 — Стемминг (RU + EN)\n"
                      << "3. ЛР 5 — Закон Ципфа\n"
                      << "4. ЛР 7 — Построение булева индекса\n"
                      << "5. ЛР 8 — Булев поиск\n"
                      << "6. Автотесты\n"
                      << "7. Подробный просмотр результатов\n"
                      << "0. Выход\n"
                      << "Выберите действие: ";

            std::string c;
            std::getline(std::cin, c);

            if (c == "0") break;

            if (c == "1") {
                tokenizerLab(root);
            } else if (c == "2") {
                stemmerLab(root);
            } else if (c == "3") {
                zipfLab(root);
            } else if (c == "4") {
                indexLab(root, index, indexReady);
            } else if (c == "5") {
                searchLab(root, index, indexReady);
            } else if (c == "7") {
                detailedResultsViewer();
            } else if (c == "6") {
                for (;;) {
                    std::cout << "\n--- Выбор набора тестов ---\n"
                              << "1. Токенизация\n2. Стемминг\n3. Закон Ципфа\n"
                              << "4. Булев индекс\n5. Булев поиск\n6. Все тесты\n0. Назад\n"
                              << "Выбор: ";
                    std::string t;
                    std::getline(std::cin, t);
                    if (t == "0") break;

                    std::string arg = t == "1" ? "tokenizer" :
                                      t == "2" ? "stemmer" :
                                      t == "3" ? "zipf" :
                                      t == "4" ? "index" :
                                      t == "5" ? "search" :
                                      t == "6" ? "all" : "";

                    if (!arg.empty()) {
                        if (!fs::exists(testsExecutable)) {
                            std::cout << "Не найден исполняемый файл тестов: "
                                      << toUtf8(testsExecutable) << "\n";
                            continue;
                        }
#ifdef _WIN32
                        std::wstring commandLine = L"\"" + testsExecutable.native() + L"\" ";
                        const std::wstring wideArg(arg.begin(), arg.end());
                        commandLine += wideArg;
                        STARTUPINFOW si{}; si.cb = sizeof(si);
                        si.dwFlags = STARTF_USESTDHANDLES;
                        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
                        si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
                        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
                        PROCESS_INFORMATION pi{};
                        std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
                        mutableCommand.push_back(L'\0');
                        const BOOL created = CreateProcessW(
                            testsExecutable.c_str(), mutableCommand.data(), nullptr, nullptr,
                            TRUE, 0, nullptr, nullptr, &si, &pi);
                        if (!created) {
                            std::cout << "Не удалось запустить тесты. Код Windows: "
                                      << GetLastError() << "\n";
                            continue;
                        }
                        WaitForSingleObject(pi.hProcess, INFINITE);
                        DWORD exitCode = 1;
                        GetExitCodeProcess(pi.hProcess, &exitCode);
                        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
                        const int rc = static_cast<int>(exitCode);
#else
                        std::string cmd = "\"" + toUtf8(testsExecutable) + "\" " + arg;
                        const int rc = std::system(cmd.c_str());
#endif
                        std::cout << "\nТестовый процесс завершился с кодом " << rc
                                  << (rc == 0 ? " (успешно)" : " (есть ошибки или сбой запуска)")
                                  << "\nОтчёты: results/test_reports/\n";
                    }
                }
            } else {
                std::cout << "Неизвестный пункт меню.\n";
            }
        }
        std::cout << "До свидания!\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "\n[КРИТИЧЕСКАЯ ОШИБКА] Исключение: " << e.what() << "\n";
        return 1;
    } catch (...) {
        std::cerr << "\n[КРИТИЧЕСКАЯ ОШИБКА] Неизвестное исключение.\n";
        return 1;
    }
}