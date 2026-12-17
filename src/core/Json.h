#pragma once
#include <string>
#include <vector>
#include <string_view>
#include <span>

namespace qg {

struct Json {
    enum Kind { Null, Boolean, Number, String, Array, Object } kind = Null;

    std::string value;
    Json();

    explicit constexpr Json(Kind type) : kind(type) {}

    Json(const Json&);
    Json(Json&&) noexcept;
    Json& operator=(const Json&);
    Json& operator=(Json&&) noexcept;
    ~Json();
    static Json parse(std::string_view);
    static Json parseFileBytes(std::string_view); // Only file-backed JSON accepts a UTF-8 BOM.
    static Json str(std::string);
    static Json num(double);
    static Json boolean(bool);
    static Json array();
    static Json object();
    const Json& operator[](std::string_view) const;
    Json& set(std::string_view, Json);
    void setString(std::string_view key, std::string_view value);
    void setNumber(std::string_view key, double value);
    void setFlag(std::string_view key, bool value);
    bool contains(std::string_view key) const;
    void push(Json item);
    std::span<Json> items();
    std::span<const Json> items() const;
    std::string text(std::string_view fallback = {}) const;
    std::string_view stringView() const;
    double number(double fallback = 0) const;
    bool flag(bool fallback = false) const;
    std::string dump() const;

private:
    friend class JsonReader;
    const Json* find(std::string_view key) const;
    void append(std::string& out) const;
    std::string name;
    std::vector<Json> children;
};

} // namespace qg
