#include "stemmer.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace {
bool vowelAt(const std::string& s, std::size_t p) {
    if (p + 1 >= s.size()) return false;
    const std::string c = s.substr(p, 2);
    return c == "а" || c == "е" || c == "ё" || c == "и" || c == "о" ||
           c == "у" || c == "ы" || c == "э" || c == "ю" || c == "я";
}

std::size_t rvStart(const std::string& s) {
    for (std::size_t i = 0; i + 1 < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t n = (c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4)));
        if (vowelAt(s, i)) return i + n;
        i += n;
    }
    return s.size();
}

bool cut(std::string& s, std::size_t rv, const std::vector<std::string>& suffixes) {
    for (const auto& x : suffixes) {
        if (s.size() >= rv + x.size() &&
            s.compare(s.size() - x.size(), x.size(), x) == 0) {
            s.erase(s.size() - x.size());
            return true;
        }
    }
    return false;
}
} // namespace

std::string RussianStemmer::stem(const std::string& input) const {
    if (input.size() < 4 ||
        (input.find("\xD0") == std::string::npos &&
         input.find("\xD1") == std::string::npos)) {
        return input;
    }
    std::string w = input;
    const std::size_t rv = rvStart(w);

    if (!cut(w, rv, {"ивши", "ывши", "ившись", "ывшись", "ив", "ыв", "вшись", "вши", "в"})) {
        cut(w, rv, {"ся", "сь"});
        bool adj = cut(w, rv, {"ее", "ие", "ые", "ое", "ими", "ыми", "ей", "ий", "ый", "ой",
                               "ем", "им", "ым", "ом", "его", "ого", "ему", "ому", "их", "ых",
                               "ую", "юю", "ая", "яя", "ою", "ею"});
        if (!adj && !cut(w, rv, {"ла", "на", "ете", "йте", "ли", "й", "л", "ем", "н", "ло", "но",
                                 "ет", "ют", "ть", "ешь", "нно", "ила", "ыла", "ена", "ейте",
                                 "уйте", "ит", "ыт", "ишь", "ую", "ю", "ат", "ят", "ует", "уют"})) {
            cut(w, rv, {"иями", "ями", "ами", "ией", "иям", "ием", "иях", "ев", "ов", "ие", "ье",
                        "еи", "ии", "ей", "ой", "ий", "й", "ия", "ья", "я", "а", "е", "и", "о",
                        "у", "ы", "ь", "ю", "ею", "ом", "ем", "ам", "ям", "ах", "ях", "ою"});
        }
    }
    cut(w, rv, {"и"});
    cut(w, rv, {"ость", "ост"});
    if (!cut(w, rv, {"ейше", "ейш"})) {
        if (w.size() >= 4 && w.compare(w.size() - 4, 4, "нн") == 0) {
            w.erase(w.size() - 2);
        } else {
            cut(w, rv, {"ь"});
        }
    }
    return w.empty() ? input : w;
}

// ---------- PorterStemmer ----------

namespace {

struct PorterState {
    std::string b;
    long k = 0, k0 = 0, j = 0;

    bool cons(long i) const {
        char c = b[i];
        if (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u') return false;
        if (c == 'y') return (i == k0) ? true : !cons(i - 1);
        return true;
    }

    long m() const {
        long n = 0, i = k0;
        while (true) {
            while (i <= j && cons(i)) ++i;
            if (i > j) return n;
            while (i <= j && !cons(i)) ++i;
            if (i > j) return n;
            ++n;
        }
    }

    bool vowelinstem() const {
        for (long i = k0; i <= j; ++i) if (!cons(i)) return true;
        return false;
    }

    bool doublec(long i) const {
        if (i < k0 + 1) return false;
        return b[i] == b[i - 1] && cons(i);
    }

    bool cvc(long i) const {
        if (i < k0 + 2 || !cons(i) || cons(i - 1) || !cons(i - 2)) return false;
        char c = b[i];
        return c != 'w' && c != 'x' && c != 'y';
    }

    bool ends(const char* s) {
        long len = (long)std::strlen(s);
        if (len == 0 || len > k - k0 + 1) return false;
        if (b.compare(k - len + 1, len, s) != 0) return false;
        j = k - len;
        return true;
    }

    void setto(const char* s) {
        b = b.substr(0, j + 1) + s + b.substr(k + 1);
        k = j + (long)std::strlen(s);
    }

    void r(const char* s) { if (m() > 0) setto(s); }
};

} // namespace

std::string PorterStemmer::stem(const std::string& word) const {
    // Только чистый ASCII-латинский алфавит.
    for (unsigned char c : word) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return word;
    }
    if (word.size() < 3) return word;

    PorterState st;
    st.b = word;
    for (auto& c : st.b) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    st.k = (long)st.b.size() - 1;
    st.k0 = 0;
    st.j = 0;

    // ---- Extension: superlative -iest / -est (не входит в классический Porter) ----
    // biggest -> big, tallest -> tall, happiest -> happy
    long saved_j = st.j;
    if (st.k >= 4) {
        if (st.ends("iest")) {
            st.setto("y");
        } else if (st.ends("est")) {
            bool ok = st.doublec(st.j);
            if (ok) {
                // Известные слова на -est, не являющиеся superlative.
                const char* blacklist[] = {"arrest", "suggest", "attest"};
                for (const char* w : blacklist) {
                    if (st.b == w) { ok = false; break; }
                }
            }
            if (ok) {
                st.setto("");  // biggest -> bigg
                if (st.doublec(st.k)) {
                    st.k -= 1;
                    char c = st.b[st.k];
                    if (c == 'l' || c == 's' || c == 'z') st.k += 1;
                }
            } else {
                st.j = saved_j;
            }
        }
    }

    // Step 1a: plurals
    if (st.b[st.k] == 's') {
        if (st.ends("sses")) st.k -= 2;
        else if (st.ends("ies")) st.setto("i");
        else if (st.k >= 1 && st.b[st.k - 1] != 's') st.k -= 1;
    }

    // Step 1b: -ed, -ing
    if (st.ends("eed")) {
        if (st.m() > 0) st.k -= 1;
    } else if ((st.ends("ed") || st.ends("ing")) && st.vowelinstem()) {
        st.k = st.j;
        if (st.ends("at")) st.setto("ate");
        else if (st.ends("bl")) st.setto("ble");
        else if (st.ends("iz")) st.setto("ize");
        else if (st.doublec(st.k)) {
            st.k -= 1;
            char c = st.b[st.k];
            if (c == 'l' || c == 's' || c == 'z') st.k += 1;
        } else if (st.m() == 1 && st.cvc(st.k)) {
            st.setto("e");
        }
    }

    // Step 1c: y -> i
    if (st.ends("y") && st.vowelinstem()) st.b[st.k] = 'i';

    // Step 2: complex suffixes
    if (st.k >= 1) {
        char ch = st.b[st.k - 1];
        if (ch == 'a') {
            if (st.ends("ational")) st.r("ate");
            else if (st.ends("tional")) st.r("tion");
        } else if (ch == 'c') {
            if (st.ends("enci")) st.r("ence");
            else if (st.ends("anci")) st.r("ance");
        } else if (ch == 'e') {
            if (st.ends("izer")) st.r("ize");
        } else if (ch == 'l') {
            if (st.ends("bli")) st.r("ble");
            else if (st.ends("alli")) st.r("al");
            else if (st.ends("entli")) st.r("ent");
            else if (st.ends("eli")) st.r("e");
            else if (st.ends("ousli")) st.r("ous");
        } else if (ch == 'o') {
            if (st.ends("ization")) st.r("ize");
            else if (st.ends("ation")) st.r("ate");
            else if (st.ends("ator")) st.r("ate");
        } else if (ch == 's') {
            if (st.ends("alism")) st.r("al");
            else if (st.ends("iveness")) st.r("ive");
            else if (st.ends("fulness")) st.r("ful");
            else if (st.ends("ousness")) st.r("ous");
        } else if (ch == 't') {
            if (st.ends("aliti")) st.r("al");
            else if (st.ends("iviti")) st.r("ive");
            else if (st.ends("biliti")) st.r("ble");
        } else if (ch == 'g') {
            if (st.ends("logi")) st.r("log");
        }
    }

    // Step 3: derivational suffixes
    if (st.k >= 1) {
        char ch = st.b[st.k];
        if (ch == 'e') {
            if (st.ends("icate")) st.r("ic");
            else if (st.ends("ative")) st.r("");
            else if (st.ends("alize")) st.r("al");
        } else if (ch == 'i') {
            if (st.ends("iciti")) st.r("ic");
        } else if (ch == 'l') {
            if (st.ends("ical")) st.r("ic");
            else if (st.ends("ful")) st.r("");
        } else if (ch == 's') {
            if (st.ends("ness")) st.r("");
        }
    }

    // Step 4: remove certain suffixes if m > 1
    if (st.k > 0) {
        char ch = st.b[st.k - 1];
        bool matched = false;
        if (ch == 'a') {
            matched = st.ends("al");
        } else if (ch == 'c') {
            if (st.ends("ance")) matched = true;
            else if (st.ends("ence")) matched = true;
        } else if (ch == 'e') {
            matched = st.ends("er");
        } else if (ch == 'i') {
            matched = st.ends("ic");
        } else if (ch == 'l') {
            if (st.ends("able")) matched = true;
            else if (st.ends("ible")) matched = true;
        } else if (ch == 'n') {
            if (st.ends("ant")) matched = true;
            else if (st.ends("ement")) matched = true;
            else if (st.ends("ment")) matched = true;
            else if (st.ends("ent")) matched = true;
        } else if (ch == 'o') {
            if (st.ends("ion") && st.j >= 0 &&
                (st.b[st.j] == 's' || st.b[st.j] == 't')) matched = true;
            else if (st.ends("ou")) matched = true;
        } else if (ch == 's') {
            matched = st.ends("ism");
        } else if (ch == 't') {
            if (st.ends("ate")) matched = true;
            else if (st.ends("iti")) matched = true;
        } else if (ch == 'u') {
            matched = st.ends("ous");
        } else if (ch == 'v') {
            matched = st.ends("ive");
        } else if (ch == 'z') {
            matched = st.ends("ize");
        }
        if (matched && st.m() > 1) st.k = st.j;
    }

    // Step 5a: remove final -e
    st.j = st.k;
    if (st.k >= 0 && st.b[st.k] == 'e') {
        long a = st.m();
        if (a > 1 || (a == 1 && st.k >= 1 && !st.cvc(st.k - 1))) st.k -= 1;
    }
    // Step 5b: -ll -> -l
    if (st.k >= 1 && st.b[st.k] == 'l' && st.doublec(st.k) && st.m() > 1) st.k -= 1;

    return st.b.substr(0, st.k + 1);
}

// ---------- UnifiedStemmer ----------

std::string UnifiedStemmer::stem(const std::string& word) const {
    if (word.empty()) return word;

    bool has_cyr = false, has_lat = false;
    for (unsigned char c : word) {
        if (c >= 0xD0 && c <= 0xD1) { has_cyr = true; break; }
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) has_lat = true;
    }
    if (has_cyr) {
        static const RussianStemmer rs;
        return rs.stem(word);
    }
    if (has_lat) {
        static const PorterStemmer ps;
        return ps.stem(word);
    }
    return word;
}