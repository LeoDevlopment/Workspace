#include "index.h"
#include "boolean_search.h"
#include "index_io.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <ios>
#include <limits>
#include <memory>
#include <sstream>
#include <utility>

BooleanIndex::BooleanIndex() : index_(new InvertedIndex()) {}

void BooleanIndex::clear() {
    index_->clear();
    docs_.clear();
}

void BooleanIndex::addDocument(const std::string& path,
                               const std::vector<std::string>& terms) {
    docs_.push_back({path});
    index_->add_document(path, terms);
}

std::size_t BooleanIndex::vocabularySize() const { return index_->vocabulary_size(); }

std::size_t BooleanIndex::postingFrequency(const std::string& term) const {
    const PostingList* pl = index_->get_posting_list(term);
    return pl ? pl->postings.size() : 0;
}

// =============================================================================
//  save — пишет гибридный формат MAIIR3
// =============================================================================
bool BooleanIndex::save(const std::string& file) const {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    out << "MAIIR3\n";
    out << docs_.size() << "\n";
    for (const auto& d : docs_) out << d.path << "\n";

    const auto sorted_terms = terms();
    out << sorted_terms.size() << "\n";

    for (const auto& term : sorted_terms) {
        const PostingList* pl = index_->get_posting_list(term);
        const std::size_t df = pl ? pl->postings.size() : 0;
        out << term << "\n" << df << "\n";

        std::uint32_t prev = 0;
        for (std::size_t k = 0; k < df; ++k) {
            const auto id = static_cast<std::uint32_t>(pl->postings[k].doc_id);
            index_io::writeVarint(out, (k == 0) ? id : id - prev);
            prev = id;
        }
    }
    out.flush();
    return out.good();
}

// =============================================================================
//  saveLegacyV1 — старый текстовый формат
// =============================================================================
bool BooleanIndex::saveLegacyV1(const std::string& file) const {
    std::ofstream o(file);
    if (!o) return false;
    o << "MAIIR1\n" << docs_.size() << "\n";
    for (const auto& d : docs_) o << d.path << "\n";
    o << index_->vocabulary_size() << "\n";
    index_->for_each_term([&](const std::string& term, const PostingList& pl) {
        o << term << "\n" << pl.postings.size();
        for (const auto& p : pl.postings) o << " " << p.doc_id;
        o << "\n";
    });
    return static_cast<bool>(o);
}

// =============================================================================
//  load — автоопределение версии
// =============================================================================
bool BooleanIndex::load(const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;

    char header[8] = {};
    if (!in.read(header, 7)) return false;

    if (std::memcmp(header, "MAIIR2\0", 7) == 0) {
        in.seekg(7, std::ios::beg);
        return loadBinaryV2(in);
    }

    in.clear();
    in.seekg(0, std::ios::beg);
    std::string sig;
    if (!std::getline(in, sig)) return false;
    if (!sig.empty() && sig.back() == '\r') sig.pop_back();

    if (sig == "MAIIR3") return loadHybridV3(in);
    if (sig == "MAIIR1") { in.close(); return loadLegacyV1(file); }
    return false;
}

// =============================================================================
//  loadHybridV3 — чтение MAIIR3
// =============================================================================
bool BooleanIndex::loadHybridV3(std::istream& in) {
    BooleanIndex fresh;
    std::string line;

    if (!std::getline(in, line)) return false;
    std::size_t doc_count = 0;
    try { doc_count = std::stoull(line); } catch (...) { return false; }
    if (doc_count > kMaxDocs) return false;

    for (std::size_t i = 0; i < doc_count; ++i) {
        std::string path;
        if (!std::getline(in, path)) return false;
        if (!path.empty() && path.back() == '\r') path.pop_back();
        fresh.addDocument(path, {});
    }

    if (!std::getline(in, line)) return false;
    std::size_t vocab_count = 0;
    try { vocab_count = std::stoull(line); } catch (...) { return false; }
    if (vocab_count > kMaxVocab) return false;

    for (std::size_t t = 0; t < vocab_count; ++t) {
        std::string term;
        if (!std::getline(in, term)) return false;
        if (!term.empty() && term.back() == '\r') term.pop_back();

        if (!std::getline(in, line)) return false;
        std::size_t df = 0;
        try { df = std::stoull(line); } catch (...) { return false; }
        if (df > doc_count) return false;

        PostingList pl;
        pl.postings.reserve(df);
        std::uint32_t prev = 0;
        for (std::size_t k = 0; k < df; ++k) {
            std::uint32_t delta = 0;
            if (!index_io::readVarint(in, delta)) return false;
            const std::uint32_t id = (k == 0) ? delta : prev + delta;
            if (id >= doc_count) return false;
            if (k > 0 && id <= prev) return false;
            pl.postings.push_back(Posting(id, 1));
            prev = id;
        }
        fresh.index_->insert_posting_list(term, pl);
    }

    if (in.peek() != EOF) return false;
    *this = std::move(fresh);
    return true;
}

// =============================================================================
//  loadBinaryV2 — чтение старого полностью бинарного формата
// =============================================================================
bool BooleanIndex::loadBinaryV2(std::istream& in) {
    BooleanIndex fresh;
    std::uint32_t doc_count = 0;
    if (!index_io::readU32(in, doc_count) || doc_count > kMaxDocs) return false;
    for (std::uint32_t i = 0; i < doc_count; ++i) {
        std::string path;
        if (!index_io::readString(in, path)) return false;
        fresh.addDocument(path, {});
    }
    std::uint32_t vocab_count = 0;
    if (!index_io::readU32(in, vocab_count) || vocab_count > kMaxVocab) return false;
    for (std::uint32_t t = 0; t < vocab_count; ++t) {
        std::string term;
        if (!index_io::readString(in, term)) return false;
        std::uint32_t df = 0;
        if (!index_io::readU32(in, df) || df > doc_count) return false;
        PostingList pl;
        pl.postings.reserve(df);
        std::uint32_t prev = 0;
        for (std::uint32_t k = 0; k < df; ++k) {
            std::uint32_t delta = 0;
            if (!index_io::readVarint(in, delta)) return false;
            const std::uint32_t id = (k == 0) ? delta : prev + delta;
            if (id >= doc_count) return false;
            pl.postings.push_back(Posting(id, 1));
            prev = id;
        }
        fresh.index_->insert_posting_list(term, pl);
    }
    if (in.peek() != EOF) return false;
    *this = std::move(fresh);
    return true;
}

// =============================================================================
//  loadLegacyV1 — чтение старого MAIIR1
// =============================================================================
bool BooleanIndex::loadLegacyV1(const std::string& file) {
    std::ifstream in(file);
    if (!in) return false;

    std::string magic;
    if (!std::getline(in, magic)) return false;
    if (!magic.empty() && magic.back() == '\r') magic.pop_back();
    if (magic != "MAIIR1") return false;

    std::size_t document_count = 0;
    if (!(in >> document_count)) return false;
    if (document_count > kMaxDocs) return false;
    in.ignore(std::numeric_limits<std::streamsize>::max(), '\n');

    std::vector<Document> loaded_docs;
    loaded_docs.reserve(document_count);
    std::unique_ptr<InvertedIndex> loaded_index(new InvertedIndex());

    for (std::size_t i = 0; i < document_count; ++i) {
        std::string path;
        if (!std::getline(in, path)) return false;
        if (!path.empty() && path.back() == '\r') path.pop_back();
        loaded_docs.push_back({path});
        loaded_index->add_document_name(path);
    }

    std::size_t vocabulary_count = 0;
    if (!(in >> vocabulary_count)) return false;
    if (vocabulary_count > kMaxVocab) return false;
    in.ignore(std::numeric_limits<std::streamsize>::max(), '\n');

    for (std::size_t i = 0; i < vocabulary_count; ++i) {
        std::string term;
        if (!std::getline(in, term)) return false;
        if (!term.empty() && term.back() == '\r') term.pop_back();

        std::size_t posting_count = 0;
        if (!(in >> posting_count)) return false;

        PostingList postings;
        postings.postings.reserve(posting_count);
        for (std::size_t j = 0; j < posting_count; ++j) {
            std::size_t doc_id = 0;
            if (!(in >> doc_id) || doc_id >= document_count) return false;
            postings.postings.push_back(Posting(doc_id, 1));
        }
        in.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
        loaded_index->insert_posting_list(term, postings);
    }

    if (!in && !in.eof()) return false;
    docs_ = std::move(loaded_docs);
    index_ = std::move(loaded_index);
    return true;
}

// =============================================================================
//  Остальные методы без изменений
// =============================================================================
std::vector<int> BooleanIndex::documentsForTerm(const std::string& term) const {
    std::vector<int> ids;
    const PostingList* pl = index_->get_posting_list(term);
    if (!pl) return ids;
    ids.reserve(pl->postings.size());
    for (const auto& posting : pl->postings) {
        if (posting.doc_id < docs_.size()) ids.push_back(static_cast<int>(posting.doc_id));
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

std::vector<std::string> BooleanIndex::terms() const {
    std::vector<std::string> result;
    result.reserve(index_->vocabulary_size());
    index_->for_each_term([&](const std::string& term, const PostingList&) { result.push_back(term); });
    std::sort(result.begin(), result.end());
    return result;
}

bool BooleanIndex::saveCatalog(const std::string& file) const {
    std::ofstream out(file, std::ios::binary);
    if (!out) return false;
    out << "# Полный каталог инвертированного индекса\n\n";
    out << "Формат: термин → число документов → номера документов и ссылки на оригиналы.\n\n";
    for (const auto& term : terms()) {
        const auto ids = documentsForTerm(term);
        out << "## " << term << "\n\nДокументов: " << ids.size() << "\n\n";
        for (int id : ids) {
            std::string path = docs_[static_cast<std::size_t>(id)].path;
            std::replace(path.begin(), path.end(), '\\', '/');
            std::string uri = (!path.empty() && path.front() == '/') ? "file://" : "file:///";
            for (unsigned char c : path) {
                if (c == ' ') uri += "%20";
                else if (c == '#') uri += "%23";
                else if (c == '%') uri += "%25";
                else uri += static_cast<char>(c);
            }
            out << "- Документ " << (id + 1) << ": [открыть оригинал](<" << uri << ">)\n";
        }
        out << "\n";
    }
    return static_cast<bool>(out);
}

bool BooleanIndex::saveDetailed(const std::string& file) const {
    std::ofstream out(file);
    if (!out) return false;
    out << "term,document_frequency,document_ids,document_paths\n";
    index_->for_each_term([&](const std::string& term, const PostingList& pl) {
        out << '"'; for (char c : term) { if (c == '"') out << '"'; out << c; } out << "\","
            << pl.postings.size() << ",\"";
        for (std::size_t i = 0; i < pl.postings.size(); ++i) {
            if (i) out << ';';
            out << pl.postings[i].doc_id;
        }
        out << "\",\"";
        for (std::size_t i = 0; i < pl.postings.size(); ++i) {
            if (i) out << ';';
            const auto id = pl.postings[i].doc_id;
            if (id < docs_.size()) {
                for (char c : docs_[id].path) { if (c == '"') out << '"'; out << c; }
            }
        }
        out << "\"\n";
    });
    return static_cast<bool>(out);
}

std::vector<int> BooleanIndex::evaluate(const std::string& query,
                                        std::string& error) const {
    error.clear();
    BooleanSearch searcher(*index_);
    auto results = searcher.search(query, static_cast<size_t>(-1));

    if (!searcher.error().empty()) {
        error = searcher.error();
        return {};
    }

    std::vector<int> ids;
    ids.reserve(results.size());
    for (const auto& r : results) {
        for (size_t i = 0; i < docs_.size(); ++i) {
            if (docs_[i].path == r.doc_id) { ids.push_back(static_cast<int>(i)); break; }
        }
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}