#ifndef MAI_INDEX_H
#define MAI_INDEX_H

#include <cstddef>
#include <cstdint>
#include <istream>
#include <memory>
#include <string>
#include <vector>
#include "inverted_index.h"

struct Document {
    std::string path;
};

class BooleanIndex {
private:
    std::unique_ptr<InvertedIndex> index_;
    std::vector<Document> docs_;

    static constexpr std::uint32_t kMaxDocs  = 1u << 28;
    static constexpr std::uint32_t kMaxVocab = 1u << 28;

    bool loadBinaryV2(std::istream& in);   // для обратной совместимости, если файл уже создан
    bool loadHybridV3(std::istream& in);   // новый формат: текст + бинарные ID
    bool loadLegacyV1(const std::string& file); // самый старый формат

public:
    BooleanIndex();
    BooleanIndex(BooleanIndex&&) = default;
    BooleanIndex& operator=(BooleanIndex&&) = default;

    void clear();
    void addDocument(const std::string& path, const std::vector<std::string>& terms);

    bool save(const std::string& file) const;            // пишет MAIIR3
    bool saveLegacyV1(const std::string& file) const;    // пишет MAIIR1 (для тестов)
    bool saveDetailed(const std::string& file) const;
    bool load(const std::string& file);                  // автоопределение версии

    std::vector<int> evaluate(const std::string& query, std::string& error) const;

    const std::vector<Document>& documents() const { return docs_; }
    std::size_t vocabularySize() const;
    std::size_t postingFrequency(const std::string& term) const;
    std::vector<int> documentsForTerm(const std::string& term) const;
    std::vector<std::string> terms() const;
    bool saveCatalog(const std::string& file) const;
};

#endif // MAI_INDEX_H