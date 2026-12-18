// mac — Copy a borrowed wide string into ARC-managed Foundation storage, including embedded NULs.
#pragma once
#include "core/Core.h"
#import <Foundation/Foundation.h>

namespace qg {
inline NSString* stringValue(std::wstring_view text) {
    const auto bytes = wideToUtf8(text);
    return [[NSString alloc] initWithBytes:bytes.data() length:bytes.size() encoding:NSUTF8StringEncoding];
}
} // namespace qg
