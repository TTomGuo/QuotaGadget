#pragma once
#include <stdexcept>

namespace qg::test {
inline void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <class F> void rejects(F operation, const char* message) {
    try {
        operation();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}
} // namespace qg::test
