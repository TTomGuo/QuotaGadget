#include "Json.h"
#include "core/Error.h"
#include "Utf8.h"
#include <charconv>
#include <utility>

#ifdef _WINDOWS_
#error "core must not include Win32 headers"
#endif

namespace qg {
namespace {
[[noreturn]] void invalid() {
    fail("Invalid JSON");
}
} // namespace

class JsonReader {
    std::string_view input;
    size_t pos = 0;
    char peek() const { return pos < input.size() ? input[pos] : '\0'; }
    bool take(char c) {
        if (peek() != c) return false;
        ++pos;
        return true;
    }
    void space() {
        const auto next = input.find_first_not_of(" \t\r\n", pos);
        pos = next == input.npos ? input.size() : next;
    }
    unsigned hex() {
        const auto digits = input.substr(pos, 4);
        unsigned code{};
        const auto end = digits.data() + digits.size();
        const auto parsed = std::from_chars(digits.data(), end, code, 16);
        if (digits.size() != 4 || parsed.ec != std::errc{} || parsed.ptr != end) invalid();
        pos += 4;
        return code;
    }
    std::string string() {
        if (!take('"')) invalid();
        std::string out;
        while (!take('"')) {
            unsigned c = static_cast<unsigned char>(peek());
            if (c < 32) invalid();
            if (c >= 128) {
                const auto start = pos;
                readUtf8Scalar(input, pos);
                out.append(input.substr(start, pos - start));
                continue;
            }
            ++pos;
            if (c != '\\')
                out += static_cast<char>(c);
            else {
                char e = peek();
                if (!e) invalid();
                ++pos;
                if (e == 'u') {
                    unsigned u = hex();
                    if (u >= 0xd800 && u <= 0xdbff) {
                        if (!take('\\') || !take('u')) invalid();
                        unsigned low = hex();
                        if (low < 0xdc00 || low > 0xdfff) invalid();
                        u = 0x10000 + ((u - 0xd800) << 10) + low - 0xdc00;
                    } else if (u >= 0xdc00 && u <= 0xdfff)
                        invalid();
                    appendUtf8Scalar(out, u);
                } else {
                    constexpr std::string_view escapes = "\"\\/bfnrt";
                    auto index = escapes.find(e);
                    if (index == escapes.npos) invalid();
                    out += "\"\\/\b\f\n\r\t"[index];
                }
            }
        }
        return out;
    }
    bool digit() const { return peek() >= '0' && peek() <= '9'; }
    void digits() {
        if (!digit()) invalid();
        while (digit()) ++pos;
    }
    Json node(unsigned depth) {
        space();
        if (depth > 128) invalid();
        if (take('{')) {
            Json result = Json::object();
            space();
            if (!take('}')) {
                do {
                    space();
                    auto name = string();
                    space();
                    if (!take(':')) invalid();
                    auto child = node(depth + 1);
                    child.name = std::move(name);
                    result.children.push_back(std::move(child));
                    space();
                } while (take(','));
                if (!take('}')) invalid();
            }
            return result;
        }
        if (take('[')) {
            Json result = Json::array();
            space();
            if (!take(']')) {
                do {
                    result.children.push_back(node(depth + 1));
                    space();
                } while (take(','));
                if (!take(']')) invalid();
            }
            return result;
        }
        if (peek() == '"') return Json::str(string());
        for (auto word : {std::string_view("null"), std::string_view("false"), std::string_view("true")}) {
            if (input.substr(pos, word.size()) == word) {
                pos += word.size();
                return word == "null" ? Json{} : Json::boolean(word == "true");
            }
        }
        size_t start = pos;
        take('-');
        if (!take('0')) digits();
        if (take('.')) digits();
        if (take('e') || take('E')) {
            if (!take('-')) take('+');
            digits();
        }
        Json n;
        n.kind = Json::Number;
        n.value = input.substr(start, pos - start);
        return n;
    }

public:
    explicit JsonReader(std::string_view s) : input(s) {}
    Json read() {
        Json result = node(0);
        space();
        if (pos != input.size()) invalid();
        return result;
    }
};

Json Json::parse(std::string_view s) {
    return JsonReader(s).read();
}

} // namespace qg
