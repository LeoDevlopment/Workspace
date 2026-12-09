#include "boolean_search.h"
#include <cmath>
#include <algorithm>

BooleanSearch::BooleanSearch(const InvertedIndex& index) : index_(index), qpos_(0) {}

std::vector<size_t> BooleanSearch::intersect(const std::vector<size_t>& a,
                                             const std::vector<size_t>& b) {
    std::vector<size_t> result;
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) { result.push_back(a[i]); ++i; ++j; }
        else if (a[i] < b[j]) ++i;
        else ++j;
    }
    return result;
}

std::vector<size_t> BooleanSearch::unite(const std::vector<size_t>& a,
                                         const std::vector<size_t>& b) {
    std::vector<size_t> result;
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) { result.push_back(a[i]); ++i; ++j; }
        else if (a[i] < b[j]) { result.push_back(a[i]); ++i; }
        else { result.push_back(b[j]); ++j; }
    }
    while (i < a.size()) result.push_back(a[i++]);
    while (j < b.size()) result.push_back(b[j++]);
    return result;
}

std::vector<size_t> BooleanSearch::subtract(const std::vector<size_t>& a,
                                            const std::vector<size_t>& b) {
    std::vector<size_t> result;
    size_t i = 0, j = 0;
    while (i < a.size()) {
        if (j >= b.size() || a[i] < b[j]) { result.push_back(a[i]); ++i; }
        else if (a[i] == b[j]) { ++i; ++j; }
        else ++j;
    }
    return result;
}

std::vector<size_t> BooleanSearch::all_doc_ids() {
    std::vector<size_t> result;
    size_t n = index_.document_count();
    result.reserve(n);
    for (size_t i = 0; i < n; ++i) result.push_back(i);
    return result;
}

std::vector<BooleanSearch::QToken> BooleanSearch::lex(const std::string& q) {
    std::vector<QToken> result;
    size_t i = 0;
    while (i < q.size()) {
        unsigned char c = q[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { ++i; continue; }
        if (c == '(') { result.push_back({TokType::LPAREN, ""}); ++i; continue; }
        if (c == ')') { result.push_back({TokType::RPAREN, ""}); ++i; continue; }
        if (c == '!' && (i + 1 >= q.size() || q[i + 1] != '=')) {
            result.push_back({TokType::NOT_OP, ""}); ++i; continue;
        }
        if (c == '&' && i + 1 < q.size() && q[i + 1] == '&') {
            result.push_back({TokType::AND_OP, ""}); i += 2; continue;
        }
        if (c == '|' && i + 1 < q.size() && q[i + 1] == '|') {
            result.push_back({TokType::OR_OP, ""}); i += 2; continue;
        }

        std::string word;
        while (i < q.size()) {
            unsigned char ch = q[i];
            if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' ||
                ch == '(' || ch == ')' || ch == '!') break;
            if (ch == '&' && i + 1 < q.size() && q[i + 1] == '&') break;
            if (ch == '|' && i + 1 < q.size() && q[i + 1] == '|') break;
            word += static_cast<char>(ch);
            ++i;
        }
        if (word.empty()) { ++i; continue; }

        // Полное приведение к нижнему регистру (Latin + Cyrillic)
        std::string lword;
        for (size_t k = 0; k < word.size(); ) {
            unsigned char c = word[k];
            if (c < 0x80) {
                lword += static_cast<char>((c >= 'A' && c <= 'Z') ? c + 32 : c);
                ++k;
            } else if ((c == 0xD0 || c == 0xD1) && k + 1 < word.size()) {
                unsigned char b = word[k + 1];
                if (c == 0xD0 && b >= 0x90 && b <= 0x9F) {       // А–П → а–п
                    lword += static_cast<char>(0xD0); lword += static_cast<char>(b + 0x20);
                } else if (c == 0xD0 && b >= 0xA0 && b <= 0xAF) { // Р–Я → р–я
                    lword += static_cast<char>(0xD1); lword += static_cast<char>(b - 0x20);
                } else {
                    lword += static_cast<char>(c); lword += static_cast<char>(b);
                }
                k += 2;
            } else {
                lword += static_cast<char>(c);
                ++k;
            }
        }
        if (lword == "and" || lword == "и")   { result.push_back({TokType::AND_OP, ""}); continue; }
        if (lword == "or"  || lword == "или") { result.push_back({TokType::OR_OP,  ""}); continue; }
        if (lword == "not" || lword == "не")  { result.push_back({TokType::NOT_OP, ""}); continue; }
        if (word == "и" || word == "И") { result.push_back({TokType::AND_OP, ""}); continue; }
        if (word == "или" || word == "ИЛИ" || word == "Или") {
            result.push_back({TokType::OR_OP, ""}); continue;
        }
        if (word == "не" || word == "Не" || word == "НЕ") {
            result.push_back({TokType::NOT_OP, ""}); continue;
        }

        auto tokens = tokenizer_.tokenize(word);
        for (size_t t = 0; t < tokens.size(); ++t) {
            std::string stemmed = stemmer_.stem(tokens[t].text);
            result.push_back({TokType::WORD, stemmed});
        }
    }
    result.push_back({TokType::END, ""});
    return result;
}

std::vector<size_t> BooleanSearch::term_docs(const std::string& stemmed) {
    const PostingList* pl = index_.get_posting_list(stemmed);
    if (!pl) return {};
    std::vector<size_t> docs;
    docs.reserve(pl->postings.size());
    for (size_t i = 0; i < pl->postings.size(); ++i) {
        docs.push_back(pl->postings[i].doc_id);
    }
    for (size_t i = 1; i < docs.size(); ++i) {
        size_t key = docs[i];
        size_t j = i;
        while (j > 0 && docs[j - 1] > key) { docs[j] = docs[j - 1]; --j; }
        docs[j] = key;
    }
    return docs;
}

std::vector<size_t> BooleanSearch::parse_or_expr() {
    auto result = parse_and_expr();
    while (qpos_ < qtokens_.size() && qtokens_[qpos_].type == TokType::OR_OP) {
        ++qpos_;
        result = unite(result, parse_and_expr());
    }
    return result;
}

std::vector<size_t> BooleanSearch::parse_and_expr() {
    auto result = parse_unary();
    while (qpos_ < qtokens_.size()) {
        if (qtokens_[qpos_].type == TokType::AND_OP) {
            ++qpos_;
            result = intersect(result, parse_unary());
        } else if (qtokens_[qpos_].type == TokType::WORD ||
                   qtokens_[qpos_].type == TokType::NOT_OP ||
                   qtokens_[qpos_].type == TokType::LPAREN) {
            result = intersect(result, parse_unary());
        } else {
            break;
        }
    }
    return result;
}

std::vector<size_t> BooleanSearch::parse_unary() {
    if (qpos_ < qtokens_.size() && qtokens_[qpos_].type == TokType::NOT_OP) {
        ++qpos_;
        return subtract(all_doc_ids(), parse_unary());
    }
    return parse_primary();
}

std::vector<size_t> BooleanSearch::parse_primary() {
    if (qpos_ >= qtokens_.size() || qtokens_[qpos_].type == TokType::END) {
        if (error_.empty()) error_ = "Ожидался термин или '('";
        return {};
    }
    if (qtokens_[qpos_].type == TokType::LPAREN) {
        ++qpos_;
        auto result = parse_or_expr();
        if (qpos_ < qtokens_.size() && qtokens_[qpos_].type == TokType::RPAREN) {
            ++qpos_;
        } else if (error_.empty()) {
            error_ = "Не закрыта скобка";
        }
        return result;
    }
    if (qtokens_[qpos_].type == TokType::WORD) {
        std::string term = qtokens_[qpos_].text;
        ++qpos_;
        return term_docs(term);
    }
    if (error_.empty()) error_ = "Неожиданный оператор";
    return {};
}

static void merge_sr(std::vector<SearchResult>& a, std::vector<SearchResult>& t,
                     size_t l, size_t m, size_t r) {
    size_t i = l, j = m, k = l;
    while (i < m && j < r) {
        if (a[i].score >= a[j].score) t[k++] = a[i++];
        else t[k++] = a[j++];
    }
    while (i < m) t[k++] = a[i++];
    while (j < r) t[k++] = a[j++];
    for (size_t x = l; x < r; ++x) a[x] = t[x];
}

static void msort_sr(std::vector<SearchResult>& a, std::vector<SearchResult>& t,
                     size_t l, size_t r) {
    if (r - l <= 1) return;
    size_t m = l + (r - l) / 2;
    msort_sr(a, t, l, m);
    msort_sr(a, t, m, r);
    merge_sr(a, t, l, m, r);
}

std::vector<SearchResult> BooleanSearch::search(const std::string& query,
                                                size_t max_results) {
    clear_error();
    qtokens_ = lex(query);
    qpos_ = 0;

    if (qtokens_.empty() || qtokens_[0].type == TokType::END) {
        error_ = "Пустой запрос";
        return {};
    }

    auto result_docs = parse_or_expr();

    if (error_.empty() && qpos_ < qtokens_.size() &&
        qtokens_[qpos_].type != TokType::END) {
        error_ = "Лишний оператор или некорректный запрос";
    }

    if (!error_.empty()) return {};

    std::vector<std::string> pos_terms;
    bool prev_not = false;
    for (size_t i = 0; i < qtokens_.size(); ++i) {
        if (qtokens_[i].type == TokType::NOT_OP) { prev_not = true; continue; }
        if (qtokens_[i].type == TokType::WORD) {
            if (!prev_not) pos_terms.push_back(qtokens_[i].text);
            prev_not = false;
        } else {
            prev_not = false;
        }
    }
    if (pos_terms.empty()) {
        for (size_t i = 0; i < qtokens_.size(); ++i)
            if (qtokens_[i].type == TokType::WORD) pos_terms.push_back(qtokens_[i].text);
    }

    size_t N = index_.document_count();
    std::vector<double> idfs;
    idfs.reserve(pos_terms.size());
    for (size_t i = 0; i < pos_terms.size(); ++i) {
        const PostingList* pl = index_.get_posting_list(pos_terms[i]);
        double df = pl ? static_cast<double>(pl->postings.size()) : 0.0;
        idfs.push_back((df > 0 && N > 0) ? std::log10(static_cast<double>(N) / df) : 0.0);
    }

    std::vector<SearchResult> results;
    results.reserve(result_docs.size());
    for (size_t i = 0; i < result_docs.size(); ++i) {
        size_t doc_id = result_docs[i];
        double score = 0.0;
        for (size_t j = 0; j < pos_terms.size(); ++j) {
            const PostingList* pl = index_.get_posting_list(pos_terms[j]);
            if (!pl) continue;
            for (size_t k = 0; k < pl->postings.size(); ++k) {
                if (pl->postings[k].doc_id == doc_id) {
                    score += static_cast<double>(pl->postings[k].frequency) * idfs[j];
                    break;
                }
            }
        }
        results.push_back(SearchResult(index_.get_doc_id(doc_id), score));
    }

    if (results.size() > 1) {
        std::vector<SearchResult> tmp(results.size());
        msort_sr(results, tmp, 0, results.size());
    }
    if (results.size() > max_results) results.resize(max_results);
    return results;
}