// core — Parse and emit one UTF-8 JSON value without losing numeric spellings or key order.
// Parser state belongs to one call. Readers on different threads share only immutable locale data and null.

#include "Json.h"
#include "Core.h"
#include <charconv>
#include <cerrno>
#include <cstdio>
#ifdef __APPLE__
#include <xlocale.h>
#elif defined(_WIN32)
#include <locale.h>
#endif
#include <cmath>
#include <utility>

#ifdef _WINDOWS_
#error "core must not include Win32 headers"
#endif

namespace qg {

namespace {
// Failed lookups must be safe to chain without allocating or mutating a shared tree.
constinit const Json missing(Json::Null);
#if defined(__APPLE__) || defined(_WIN32)
struct NumericLocale {
#ifdef __APPLE__
    locale_t value = newlocale(LC_NUMERIC_MASK, "C", nullptr);

    ~NumericLocale() {
        if (value) freelocale(value);
    }
#else
    _locale_t value = _create_locale(LC_NUMERIC, "C");

    ~NumericLocale() {
        if (value) _free_locale(value);
    }
#endif
};

const NumericLocale numericLocale;
#endif
[[noreturn]] void invalid() {
    fail("Invalid JSON");
}

void quote(std::string& out, std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    out += '"';
    size_t start = 0;
    for (size_t i = 0; i < value.size(); ++i) {
        const auto ch = static_cast<unsigned char>(value[i]);
        if (ch >= 32 && ch != '"' && ch != '\\') continue;
        out += value.substr(start, i - start);
        if (ch < 32) {
            out += "\\u00";
            out += hex[ch >> 4];
            out += hex[ch & 15];
        } else {
            out += '\\';
            out += static_cast<char>(ch);
        }
        start = i + 1;
    }
    out += value.substr(start);
    out += '"';
}
} // namespace

void Json::append(std::string& out) const {
    switch (kind) {
    case Json::Null:
        out += "null";
        break;
    case Json::Boolean:
    case Json::Number:
        out += value;
        break;
    case Json::String:
        quote(out, value);
        break;
    case Json::Object:
    case Json::Array:
        out += kind == Object ? '{' : '[';
        for (const auto& item : children) {
            if (&item != &children.front()) out += ',';
            if (kind == Object) {
                quote(out, item.name);
                out += ':';
            }
            item.append(out);
        }
        out += kind == Object ? '}' : ']';
        break;
    }
}

Json::Json() = default;
Json::Json(const Json&) = default;
Json::Json(Json&&) noexcept = default;

Json& Json::operator=(const Json& other) {
    return *this = Json(other);
}

Json& Json::operator=(Json&&) noexcept = default;
Json::~Json() = default;

Json Json::str(std::string text) {
    Json node(String);
    node.value = std::move(text);
    return node;
}

Json Json::num(double n) {
    if (!std::isfinite(n)) invalid();
    Json node(Number);
    char digits[64];
#if defined(__APPLE__) || defined(_WIN32)
    // %.17g uses fixed notation for integers with at most 17 digits. Keep the sign of negative zero.
    if (std::abs(n) < 1e17 && n == std::trunc(n) && (n != 0 || !std::signbit(n))) {
        auto end = std::to_chars(digits, digits + sizeof(digits), static_cast<int64_t>(n)).ptr;
        node.value.assign(digits, end);
        return node;
    }
    // The C locale and 17 significant digits round-trip every finite binary64 value.
    if (!numericLocale.value) invalid();
#ifdef __APPLE__
    const int count = snprintf_l(digits, sizeof(digits), numericLocale.value, "%.17g", n);
#else
    const int count = _snprintf_s_l(digits, sizeof(digits), _TRUNCATE, "%.17g", numericLocale.value, n);
#endif
    if (count <= 0 || static_cast<size_t>(count) >= sizeof(digits)) invalid();
    node.value.assign(digits, static_cast<size_t>(count));
#else
    const auto converted = std::to_chars(digits, digits + sizeof(digits), n);
    if (converted.ec != std::errc{}) invalid();
    node.value.assign(digits, converted.ptr);
#endif
    return node;
}

Json Json::boolean(bool enabled) {
    Json node(Boolean);
    node.value = enabled ? "true" : "false";
    return node;
}

Json Json::array(size_t capacity) {
    Json result(Array);
    result.children.reserve(capacity);
    return result;
}

Json Json::object(size_t capacity) {
    Json result(Object);
    result.children.reserve(capacity);
    return result;
}

const Json* Json::find(std::string_view key) const {
    if (kind != Object) return nullptr;
    for (auto i = children.rbegin(); i != children.rend(); ++i)
        if (i->name == key) return &*i;
    return nullptr;
}

const Json& Json::operator[](std::string_view key) const {
    if (const auto* member = find(key)) return *member;
    return missing;
}

bool Json::contains(std::string_view key) const {
    return find(key) != nullptr;
}

Json& Json::set(std::string_view key, Json node) {
    if (kind != Object) invalid();
    if (auto* field = const_cast<Json*>(find(key))) {
        node.name = std::move(field->name);
        return *field = std::move(node);
    }
    node.name = key;
    return children.emplace_back(std::move(node));
}

Json Json::replacing(std::string_view key, Json replacement) const {
    if (kind != Object) invalid();
    const auto* previous = find(key);
    auto result = object(children.size() + (previous == nullptr));
    replacement.name = key;
    for (const auto& child : children) {
        if (&child == previous)
            result.children.push_back(std::move(replacement));
        else
            result.children.push_back(child);
    }
    if (!previous) result.children.push_back(std::move(replacement));
    return result;
}

void Json::setString(std::string_view key, std::string_view text) {
    Json item(String);
    item.value = text;
    set(key, std::move(item));
}

void Json::setNumber(std::string_view key, double number) {
    set(key, num(number));
}

void Json::setFlag(std::string_view key, bool flag) {
    set(key, boolean(flag));
}

void Json::push(Json item) {
    if (kind != Array) invalid();
    children.push_back(std::move(item));
}

std::span<Json> Json::items() {
    return kind == Array ? std::span<Json>(children) : std::span<Json>{};
}

std::span<const Json> Json::items() const {
    return kind == Array ? std::span<const Json>(children) : std::span<const Json>{};
}

std::string Json::text(std::string_view fallback) const {
    return kind == String ? value : std::string(fallback);
}

std::string_view Json::stringView() const {
    return kind == String ? std::string_view(value) : std::string_view{};
}

double Json::number(double fallback) const {
    if (kind != Number || value.empty()) return fallback;
#ifdef __APPLE__
    if (!numericLocale.value) return fallback;
    char* end = nullptr;
    errno = 0;
    const double n = strtod_l(value.c_str(), &end, numericLocale.value);
    if (end != value.c_str() + value.size() || (n == 0 && errno == ERANGE)) return fallback;
#else
    double n;
    const auto end = value.data() + value.size();
    const auto converted = std::from_chars(value.data(), end, n);
    if (converted.ec != std::errc{} || converted.ptr != end) return fallback;
#endif
    return std::isfinite(n) ? n : fallback;
}

bool Json::flag(bool fallback) const {
    return kind == Boolean ? value == "true" : fallback;
}

std::string Json::dump() const {
    std::string output;
    append(output);
    return output;
}

class JsonReader {
    std::string_view input;
    size_t pos = 0;

    char peek() const { return pos < input.size() ? input[pos] : '\0'; }

    bool take(char ch) {
        if (peek() != ch) return false;
        ++pos;
        return true;
    }

    void space() {
        if (static_cast<unsigned char>(peek()) > 32) return;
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

    void string(std::string& out) {
        if (!take('"')) invalid();
        for (;;) {
            // Raw UTF-8 must satisfy the same scalar rules as escaped surrogate pairs.
            const auto start = pos;
            for (;;) {
                const auto ch = static_cast<unsigned char>(peek());
                if (ch == '"' || ch == '\\') break;
                if (ch < 32) invalid();
                if (ch < 128)
                    ++pos;
                else
                    readUtf8Scalar(input, pos);
            }
            out.append(input.substr(start, pos - start));
            if (take('"')) return;
            ++pos;
            char escape = peek();
            if (!escape) invalid();
            ++pos;
            if (escape == 'u') {
                unsigned scalar = hex();
                if (scalar >= 0xd800 && scalar <= 0xdbff) {
                    if (!take('\\') || !take('u')) invalid();
                    unsigned low = hex();
                    if (low < 0xdc00 || low > 0xdfff) invalid();
                    scalar = 0x10000 + ((scalar - 0xd800) << 10) + low - 0xdc00;
                } else if (scalar >= 0xdc00 && scalar <= 0xdfff)
                    invalid();
                appendUtf8Scalar(out, scalar);
            } else {
                constexpr std::string_view escapes = "\"\\/bfnrt";
                auto index = escapes.find(escape);
                if (index == escapes.npos) invalid();
                out += "\"\\/\b\f\n\r\t"[index];
            }
        }
    }

    bool digit() const { return peek() >= '0' && peek() <= '9'; }

    void digits() {
        if (!digit()) invalid();
        while (digit())
            ++pos;
    }

    void node(Json& result, unsigned depth) {
        space();
        // The root is depth zero. Bound recursive descent for untrusted provider documents and local files.
        if (depth > 128) invalid();
        const bool object = take('{');
        if (object || take('[')) {
            const char close = object ? '}' : ']';
            result.kind = object ? Json::Object : Json::Array;
            space();
            if (take(close)) return;
            do {
                auto& child = result.children.emplace_back();
                if (object) {
                    space();
                    string(child.name);
                    space();
                    if (!take(':')) invalid();
                }
                node(child, depth + 1);
                space();
            } while (take(','));
            if (!take(close)) invalid();
            return;
        }
        if (peek() == '"') {
            result.kind = Json::String;
            string(result.value);
            return;
        }
        static constexpr std::string_view literals[]{"null", "false", "true"};
        for (const auto word : literals) {
            if (peek() != word.front() || !input.substr(pos).starts_with(word)) continue;
            pos += word.size();
            if (word != "null") {
                result.kind = Json::Boolean;
                result.value = word;
            }
            return;
        }
        size_t start = pos;
        take('-');
        if (!take('0')) digits();
        if (take('.')) digits();
        if (take('e') || take('E')) {
            if (!take('-')) take('+');
            digits();
        }
        result.kind = Json::Number;
        // Delay conversion so unknown numeric fields outside binary64 range still round-trip.
        result.value = input.substr(start, pos - start);
    }

public:
    explicit JsonReader(std::string_view text) : input(text) {}

    Json read() {
        Json result;
        node(result, 0);
        space();
        if (pos != input.size()) invalid();
        return result;
    }
};

Json Json::parseFileBytes(std::string_view bytes) {
    if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
    return parse(bytes);
}

Json Json::parse(std::string_view text) {
    return JsonReader(text).read();
}

} // namespace qg
