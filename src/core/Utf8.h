#pragma once
#include <string>
#include <string_view>

namespace qg {

std::wstring utf8ToWide(std::string_view text);
std::string wideToUtf8(std::wstring_view text);

// Read one scalar at offset (which must be inside text), advancing past its UTF-8 bytes.
unsigned readUtf8Scalar(std::string_view text, size_t& offset);
void appendUtf8Scalar(std::string& out, unsigned scalar);

} // namespace qg
