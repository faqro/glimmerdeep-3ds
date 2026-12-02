#include "input.hpp"
#include "save.hpp"
#include "../gfx/layout.hpp"
#include <cmath>
#include <cstdlib>

InputState g_input;

namespace {
constexpr int PAD_MAX = 156;
constexpr float MOVE_DEADZONE = 0.18f;
constexpr float MOVE_DIGITAL = 0.32f;
constexpr float AIM_DEADZONE = 0.30f;
constexpr uint32_t DPAD_BITS = KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT;
constexpr uint32_t CSTICK_BITS = KEY_CSTICK_UP | KEY_CSTICK_DOWN | KEY_CSTICK_LEFT | KEY_CSTICK_RIGHT;

// Normalised stick magnitude (0..1) after removing the dead zone, with the direction kept
bool stickVec(int rx, int ry, float dead, float& x, float& y) {
    const float fx = (float)rx / PAD_MAX, fy = (float)ry / PAD_MAX;
    const float mag = std::sqrt(fx * fx + fy * fy);
    if (mag < dead) { x = y = 0.0f; return false; }
    const float scaled = std::fmin(1.0f, (mag - dead) / (1.0f - dead));
    x = fx / mag * scaled;
    y = fy / mag * scaled;
    return true;
}
} // namespace

void InputState::init() {
    hidInit();
    irrstInit();
    bool isNew = false;
    if (R_SUCCEEDED(APT_CheckNew3DS(&isNew))) isNew3ds_ = isNew;
    ready_ = true;
}

void InputState::shutdown() {
    if (!ready_) return;
    irrstExit();
    hidExit();
    ready_ = false;
}

void InputState::update() {
    hidScanInput();
    irrstScanInput();
    held = hidKeysHeld() | irrstKeysHeld();
    down = held & ~prevHeld_;
    up = ~held & prevHeld_;
    prevHeld_ = held;

    circlePosition cp{};
    hidCircleRead(&cp);
    cpadX_ = cp.dx;
    cpadY_ = cp.dy;
    circlePosition cs{};
    irrstCstickRead(&cs);
    cstickX_ = cs.dx;
    cstickY_ = cs.dy;

    // A Circle Pad Pro has no query of its own: the first sign of life from its stick or ZL / ZR marks it as attached
    if (!cppSeen_ && !isNew3ds_) {
        if (std::abs(cstickX_) > 40 || std::abs(cstickY_) > 40 || (held & (KEY_ZL | KEY_ZR | CSTICK_BITS))) cppSeen_ = true;
    }

    touchHeld = (held & KEY_TOUCH) != 0;
    touchDown = (down & KEY_TOUCH) != 0;
    touchUp = (up & KEY_TOUCH) != 0;
    if (touchHeld) {
        touchPosition tp;
        hidTouchRead(&tp);
        touchX = (int)tp.px - Gfx::SUB_CANVAS_X;
        touchY = (int)tp.py - Gfx::SUB_CANVAS_Y;
    }
}

ControlScheme InputState::scheme() const {
    const ControlScheme s = g_save.settings().controlScheme;
    return s == ControlScheme::automatic ? defaultScheme() : s;
}

void InputState::clearAll() {
    down = held = up = 0;
    touchDown = touchHeld = touchUp = false;
    cpadX_ = cpadY_ = cstickX_ = cstickY_ = 0;
}

int InputState::moveX() const {
    int dx = 0;
    if (held & KEY_DLEFT) dx -= 1;
    if (held & KEY_DRIGHT) dx += 1;
    if (dx == 0) {
        float x, y;
        stickVec(cpadX_, cpadY_, MOVE_DEADZONE, x, y);
        if (x < -MOVE_DIGITAL) dx = -1;
        else if (x > MOVE_DIGITAL) dx = 1;
    }
    return dx;
}

int InputState::moveY() const {
    int dy = 0;
    if (held & KEY_DUP) dy -= 1;
    if (held & KEY_DDOWN) dy += 1;
    if (dy == 0) {
        float x, y;
        stickVec(cpadX_, cpadY_, MOVE_DEADZONE, x, y);
        if (y > MOVE_DIGITAL) dy = -1; // stick y is up-positive
        else if (y < -MOVE_DIGITAL) dy = 1;
    }
    return dy;
}

void InputState::moveVector(int& xQ12, int& yQ12) const {
    if (held & DPAD_BITS) {
        const int dx = ((held & KEY_DRIGHT) ? 1 : 0) - ((held & KEY_DLEFT) ? 1 : 0);
        const int dy = ((held & KEY_DDOWN) ? 1 : 0) - ((held & KEY_DUP) ? 1 : 0);
        const bool diagonal = dx != 0 && dy != 0;
        xQ12 = dx * (diagonal ? 2896 : 4096);
        yQ12 = dy * (diagonal ? 2896 : 4096);
        return;
    }
    float x, y;
    if (!stickVec(cpadX_, cpadY_, MOVE_DEADZONE, x, y)) { xQ12 = yQ12 = 0; return; }
    xQ12 = (int)(x * 4096.0f);
    yQ12 = (int)(-y * 4096.0f);
}

bool InputState::aimLeftHeld() const { return !classic() && (held & KEY_L); }
bool InputState::aimRightHeld() const { return !classic() && (held & KEY_R); }

bool InputState::aimStickActive() const {
    if (!classic()) return false;
    float x, y;
    return stickVec(cstickX_, cstickY_, AIM_DEADZONE, x, y);
}

int16_t InputState::aimStickAngle() const {
    // atan2 with y pointing down, mapped onto 0..32767 brads
    const float a = std::atan2(-(float)cstickY_, (float)cstickX_);
    int v = (int)std::lround(a * (32768.0f / (2.0f * 3.14159265f)));
    return (int16_t)(v & 0x7FFF);
}

uint32_t InputState::attackMask() const { return classic() ? (KEY_ZR | KEY_X) : KEY_B; }
bool InputState::attackDown() const { return (down & attackMask()) != 0; }
bool InputState::attackHeld() const { return (held & attackMask()) != 0; }

void InputState::suppressAttack() {
    down &= ~attackMask();
    held &= ~attackMask();
}

bool InputState::dodgeDown() const { return (down & (classic() ? KEY_B : KEY_Y)) != 0; }
bool InputState::nextSlotDown() const { return (down & (classic() ? KEY_R : KEY_X)) != 0; }
bool InputState::prevSlotDown() const { return classic() && (down & KEY_L); }
bool InputState::dropDown() const { return (down & (classic() ? KEY_Y : KEY_SELECT)) != 0; }
bool InputState::mapDown() const { return classic() && (down & KEY_SELECT); }

const char* InputState::attackName() const { return classic() ? "ZR/X" : "B"; }
const char* InputState::dodgeName() const { return classic() ? "B" : "Y"; }
