// ui — Track a lifted Settings row and interpolate its neighbors without mutating account order.
// One UI thread advances motion in monotonic milliseconds. Offsets are DIPs from the first slot.

#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace qg {

// Snapshot one motion per account. Cancel before the row count changes.
class ReorderState {
    struct Motion {
        float y, from, to;
        uint64_t start = 0;
        unsigned duration = 140;
    };

    std::vector<Motion> rows;
    int raised = -1, destination = -1;
    bool held = false;

    static void aim(Motion& motion, float to, uint64_t now, unsigned duration) {
        if (motion.to != to) motion = {motion.y, motion.y, to, now, duration};
    }

public:
    static constexpr float pitch = 38, height = 34;

    // Both indices are -1 at rest. The raised row remains on top while settling after release.
    int lifted() const { return raised; }

    int target() const { return destination; }

    bool dragging() const { return held; }

    void clear() {
        rows.clear();
        raised = destination = -1;
        held = false;
    }

    // Both indices must be valid. Keep intervening rows in their original relative order.
    template <class T> static void moveToSlot(std::vector<T>& items, int from, int to) {
        auto source = items.begin() + from, destinationSlot = items.begin() + to;
        if (source < destinationSlot)
            std::rotate(source, source + 1, destinationSlot + 1);
        else
            std::rotate(destinationSlot, source, source + 1);
    }

    // Signed displacement from the logical slot, zero before motion is initialized.
    float offset(int i) const {
        return i >= 0 && static_cast<size_t>(i) < rows.size() ? rows[i].y - i * pitch : 0;
    }

    void begin(size_t count, int index) {
        if (index < 0 || static_cast<size_t>(index) >= count) return;
        if (rows.size() != count) {
            rows.clear();
            for (size_t i = 0; i < count; ++i) {
                float y = static_cast<float>(i) * pitch;
                rows.push_back({y, y, y});
            }
        }
        raised = destination = index;
        held = true;
    }

    // Return true while dragging or animating. Advance with a nondecreasing clock.
    bool advance(uint64_t now) {
        bool moving = false;
        for (auto& motion : rows) {
            if (motion.y == motion.to) continue;
            const float remaining = 1 - std::min(1.0f, static_cast<float>(now - motion.start) / motion.duration);
            motion.y = motion.to + (motion.from - motion.to) * remaining * remaining * remaining;
            if (std::abs(motion.y - motion.to) < .25f)
                motion.y = motion.to;
            else
                moving = true;
        }
        if (held || moving) return true;
        clear();
        return false;
    }

    // Clamp the raised row to the list. Crossing another slot midpoint changes the target.
    void move(float pointer, float grabOffset, uint64_t now) {
        if (!held) return;
        advance(now);
        const float last = static_cast<float>(rows.size() - 1) * pitch;
        const float y = std::clamp(pointer - grabOffset, 0.0f, last);
        rows[raised] = {y, y, y};
        destination = 0;
        for (int i = 0; i < static_cast<int>(rows.size()); ++i)
            if (i != raised && pointer >= i * pitch + height / 2) ++destination;
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            if (i == raised) continue;
            int slot = i;
            if (raised < i && i <= destination) --slot;
            if (destination <= i && i < raised) ++slot;
            aim(rows[i], slot * pitch, now, 140);
        }
    }

    // On commit, the caller has moved the account into target(). Carry its visual
    // position to the same index so releasing the pointer never jumps a frame.
    void finish(bool commit, uint64_t now) {
        if (!held) return;
        advance(now);
        if (commit) {
            moveToSlot(rows, raised, destination);
            raised = destination;
        }
        held = false;
        for (int i = 0; i < static_cast<int>(rows.size()); ++i)
            aim(rows[i], i * pitch, now, i == raised ? 100 : 140);
    }
};

} // namespace qg
