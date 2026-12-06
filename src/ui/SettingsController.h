#pragma once
#include "Layout.h"

namespace qg {

class GadgetWindow;

class SettingsController {
public:
    explicit SettingsController(GadgetWindow& host) : window(host) {}
    bool apply(const Hit&);
    void stopReorder();
    void animationFrame(uint64_t now);
    void cancelDrag();
    void moveRow(float clientY);

private:
    void add(ProviderKind);
    GadgetWindow& window;
};

} // namespace qg
