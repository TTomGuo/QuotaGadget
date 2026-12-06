#include "Json.h"
#include "core/Error.h"
#ifdef __APPLE__
#include <cerrno>
#include <cstdio>
#include <xlocale.h>
#else
#include <charconv>
#endif
#include <cmath>
#include <utility>

#ifdef _WINDOWS_
#error "core must not include Win32 headers"
#endif

namespace qg {

namespace {
constinit const Json missing(Json::Null);
#ifdef __APPLE__
struct NumericLocale {
    locale_t value = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    ~NumericLocale() { if (value) freelocale(value); }
};
const NumericLocale numericLocale;
#endif
[[noreturn]] void invalid() {
    fail("Invalid JSON");
}

void quote(std::string& out, std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    out += '"';
    for (unsigned char c : value) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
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
        out += '{';
        for (const auto& field : children) {
            if (&field != &children.front()) out += ',';
            quote(out, field.name);
            out += ':';
            field.append(out);
        }
        out += '}';
        break;
    case Json::Array:
        out += '[';
        for (const auto& item : children) {
            if (&item != &children.front()) out += ',';
            item.append(out);
        }
        out += ']';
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

Json Json::str(std::string s) {
    Json j;
    j.kind = String;
    j.value = std::move(s);
    return j;
}
Json Json::num(double n) {
    if (!std::isfinite(n)) invalid();
    Json j;
    j.kind = Number;
    char digits[64];
#ifdef __APPLE__
    if (!numericLocale.value) invalid();
    const int count = snprintf_l(digits, sizeof(digits), numericLocale.value, "%.17g", n);
    if (count <= 0 || static_cast<size_t>(count) >= sizeof(digits)) invalid();
    j.value.assign(digits, static_cast<size_t>(count));
#else
    const auto converted = std::to_chars(digits, digits + sizeof(digits), n);
    if (converted.ec != std::errc{}) invalid();
    j.value.assign(digits, converted.ptr);
#endif
    return j;
}
Json Json::boolean(bool b) {
    Json j;
    j.kind = Boolean;
    j.value = b ? "true" : "false";
    return j;
}
Json Json::array() {
    Json j;
    j.kind = Array;
    return j;
}
Json Json::object() {
    Json j;
    j.kind = Object;
    return j;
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
Json& Json::set(std::string_view key, Json j) {
    if (kind != Object) invalid();
    if (auto* field = const_cast<Json*>(find(key))) {
        j.name = std::move(field->name);
        return *field = std::move(j);
    }
    j.name = key;
    return children.emplace_back(std::move(j));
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
    std::string s;
    append(s);
    return s;
}

} // namespace qg
