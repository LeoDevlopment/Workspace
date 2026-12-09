#ifndef MAI_INDEX_IO_H
#define MAI_INDEX_IO_H

#include <cstdint>
#include <istream>
#include <ostream>
#include <string>

namespace index_io {

inline void writeU32(std::ostream& out, std::uint32_t v) {
    out.put(static_cast<char>( v        & 0xFF));
    out.put(static_cast<char>((v >>  8) & 0xFF));
    out.put(static_cast<char>((v >> 16) & 0xFF));
    out.put(static_cast<char>((v >> 24) & 0xFF));
}

inline bool readU32(std::istream& in, std::uint32_t& v) {
    unsigned char b[4];
    if (!in.read(reinterpret_cast<char*>(b), 4)) return false;
    v =  static_cast<std::uint32_t>(b[0])
      | (static_cast<std::uint32_t>(b[1]) <<  8)
      | (static_cast<std::uint32_t>(b[2]) << 16)
      | (static_cast<std::uint32_t>(b[3]) << 24);
    return true;
}

inline void writeVarint(std::ostream& out, std::uint32_t v) {
    while (v >= 0x80) {
        out.put(static_cast<char>((v & 0x7F) | 0x80));
        v >>= 7;
    }
    out.put(static_cast<char>(v));
}

inline bool readVarint(std::istream& in, std::uint32_t& v) {
    v = 0;
    int shift = 0;
    while (shift < 35) {
        int c = in.get();
        if (c == EOF) return false;
        v |= static_cast<std::uint32_t>(c & 0x7F) << shift;
        if ((c & 0x80) == 0) return true;
        shift += 7;
    }
    return false;
}

inline bool writeString(std::ostream& out, const std::string& s) {
    if (s.size() > 0xFFFFFFFFu) return false;
    writeU32(out, static_cast<std::uint32_t>(s.size()));
    out.write(s.data(), static_cast<std::streamsize>(s.size()));
    return static_cast<bool>(out);
}

inline bool readString(std::istream& in, std::string& s) {
    std::uint32_t n = 0;
    if (!readU32(in, n)) return false;
    if (n > (1u << 28)) return false;
    s.resize(n);
    if (n && !in.read(&s[0], static_cast<std::streamsize>(n))) return false;
    return true;
}

} // namespace index_io

#endif // MAI_INDEX_IO_H