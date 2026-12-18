// core — An owning JSON tree for provider replies and round-trippable settings.
// Independent trees may be used on any thread. Views borrow storage from an unmodified node.

#pragma once
#include <string>
#include <vector>
#include <string_view>
#include <span>

namespace qg {

// Value semantics. Copies own their subtrees. Replacing a node or growing its child vector can
// invalidate every reference, span or string view obtained from that subtree.
struct Json {
    // Null represents both parsed null and a missing lookup. Use contains() to distinguish them.
    enum Kind { Null, Boolean, Number, String, Array, Object } kind = Null;

    // Decoded UTF-8 for strings, original spelling for parsed numbers, true or false for booleans.
    std::string value;
    Json();

    explicit constexpr Json(Kind type) : kind(type) {}

    Json(const Json&);
    Json(Json&&) noexcept;
    Json& operator=(const Json&);
    Json& operator=(Json&&) noexcept;
    ~Json();

    // Consume one complete UTF-8 document or throw. Root depth is zero and depth above 128 is rejected.
    static Json parse(std::string_view);
    static Json parseFileBytes(std::string_view); // Only file-backed JSON accepts a UTF-8 BOM.
    // Constructed strings must already be UTF-8. num() rejects non-finite input.
    static Json str(std::string);
    static Json num(double);
    static Json boolean(bool);
    static Json array(size_t capacity = 0);
    static Json object(size_t capacity = 0);

    // The last duplicate key wins. A missing key or non-object returns an immutable null sentinel.
    const Json& operator[](std::string_view) const;
    // Object only. Take ownership of the child and replace the last matching key in place, or append it.
    Json& set(std::string_view, Json);
    // Equivalent to copy followed by set, without cloning the subtree about to be replaced.
    Json replacing(std::string_view key, Json replacement) const;
    void setString(std::string_view key, std::string_view value);
    void setNumber(std::string_view key, double value);
    void setFlag(std::string_view key, bool value);
    bool contains(std::string_view key) const;
    // Array only. Moving the child into the array may invalidate earlier items() spans.
    void push(Json item);
    // Non-arrays yield an empty span. Both overloads borrow the child vector.
    std::span<Json> items();
    std::span<const Json> items() const;

    // Typed accessors do not coerce strings, booleans or numbers. A wrong kind yields the fallback
    // or an empty view. number() also falls back when conversion cannot produce a finite double.
    std::string text(std::string_view fallback = {}) const;
    std::string_view stringView() const;
    double number(double fallback = 0) const;
    bool flag(bool fallback = false) const;
    // Preserve object order, duplicate members and unconverted number tokens when saving unknown fields.
    std::string dump() const;

private:
    friend class JsonReader;
    const Json* find(std::string_view key) const;
    void append(std::string& out) const;
    std::string name;
    std::vector<Json> children;
};

} // namespace qg
