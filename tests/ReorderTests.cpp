#include "ui/Reorder.h"
#include <array>
#include <stdexcept>

namespace qg::test {

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
bool near(float a, float b) {
    return std::abs(a - b) < .01f;
}
} // namespace

void reorderTests() {
    ReorderState drag;
    check(!drag.advance(1000), "idle reorder needs no timer");
    drag.begin(4, 0);
    drag.move(54, 10, 1000);
    check(drag.target() == 0 && near(drag.offset(0), 44), "pointer grip and neighbor midpoint");
    drag.move(55, 10, 1010);
    check(drag.target() == 1 && near(drag.offset(1), 0), "crossing starts neighbor at its displayed position");
    drag.advance(1080);
    check(near(drag.offset(1), -38 * .875f), "140 ms cubic ease-out midpoint");
    drag.move(110, 10, 1080);
    check(drag.target() == 2 && near(drag.offset(2), 0), "second neighbor starts independently");
    drag.finish(true, 1080);
    check(!drag.dragging() && drag.lifted() == 2 && near(drag.offset(2), 24),
          "drop transfers visual position to new identity index");
    check(drag.advance(1130) && near(drag.offset(2), 3), "lifted row settles in 100 ms");
    check(!drag.advance(1220) && drag.lifted() == -1 && near(drag.offset(2), 0), "drop converges and timer stops");

    drag.begin(3, 2);
    drag.move(-90, 12, 2000);
    check(drag.target() == 0 && near(drag.offset(2), -76), "lifted row clamps at first slot");
    drag.advance(2070);
    drag.finish(false, 2070);
    check(drag.lifted() == 2 && near(drag.offset(0), 38 * .875f), "cancel retains order and current positions");
    check(drag.advance(2120) && near(drag.offset(2), -9.5f), "cancel eases lifted row back to origin");
    check(!drag.advance(2210) && near(drag.offset(0), 0), "cancel stops after siblings return");

    drag.begin(3, 1);
    drag.move(200, 17, 3000);
    check(drag.target() == 2 && near(drag.offset(1), 38), "lifted row clamps at last slot");
    drag.move(10, 17, 3070);
    check(drag.target() == 0 && near(drag.offset(2), -38 * .875f), "reversing preserves neighbor continuity");
    drag.finish(true, 3070);
    check(drag.lifted() == 0 && near(drag.offset(0), 0) && near(drag.offset(1), -38),
          "upward reorder carries positions with accounts");
    check(!drag.advance(3210), "upward reorder settles");

    // Starting a second drag while cancel or drop animation is settling must
    // preserve the currently displayed positions until the pointer moves.
    drag.begin(3, 0);
    drag.move(82, 8, 4000);
    drag.finish(false, 4050);
    check(drag.advance(4080), "cancel is still settling before a new press");
    const std::array offsets{drag.offset(0), drag.offset(1), drag.offset(2)};
    drag.begin(3, 1);
    check(drag.dragging() && drag.lifted() == 1 && near(drag.offset(0), offsets[0]) &&
              near(drag.offset(1), offsets[1]) && near(drag.offset(2), offsets[2]),
          "a new Settings drag starts from the displayed positions");
    drag.finish(false, 4080);
    check(!drag.advance(4220) && drag.lifted() == -1 && drag.target() == -1 && near(drag.offset(0), 0) &&
              near(drag.offset(1), 0) && near(drag.offset(2), 0),
          "repeated cancellation restores every slot and leaves the timer inactive");
}

} // namespace qg::test
