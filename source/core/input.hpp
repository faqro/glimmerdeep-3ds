#pragma once
#include <3ds.h>
#include <cstdint>
#include "save.hpp" // ControlScheme

struct InputState {
    // Physical buttons (libctru KEY_* bits). KEY_UP/DOWN/LEFT/RIGHT cover both the D-Pad and the Circle Pad.
    uint32_t down = 0;
    uint32_t held = 0;
    uint32_t up = 0;

    // Bottom screen touch in the coordinates of the original 256x192 touch screen (the UI is centred on the 3DS's 320x240 screen)
    bool touchHeld = false;
    bool touchDown = false;
    bool touchUp = false;
    int touchX = 0;
    int touchY = 0;

    void init();
    void shutdown();
    void update();

    // Hardware that has a second analog stick: New 3DS (C-Stick), or an old 3DS once a Circle Pad Pro has shown activity
    bool hasRightStick() const { return isNew3ds_ || cppSeen_; }
    // The scheme currently in effect (the saved choice, or the hardware default while unset)
    ControlScheme scheme() const;
    ControlScheme defaultScheme() const { return hasRightStick() ? ControlScheme::classic : ControlScheme::retro; }
    bool classic() const { return scheme() == ControlScheme::classic; }
    // Drops every gameplay input for this frame (used while an overlay is open)
    void clearAll();

    // ---- Gameplay actions ----
    // Movement: -1 / 0 / 1 per axis (digital view of the D-Pad and the left stick) and the analog vector in Q12 (4096 == full tilt)
    int moveX() const;
    int moveY() const;
    void moveVector(int& xQ12, int& yQ12) const;
    // Retro: L / R rotate the aim. Classic: the right stick sets it directly (aimStickActive / aimStickAngle).
    bool aimLeftHeld() const;
    bool aimRightHeld() const;
    bool aimStickActive() const;
    int16_t aimStickAngle() const; // libnds-style brads, 0..32767 clockwise from +x (y points down)
    bool interactDown() const { return (down & KEY_A) != 0; }
    bool backDown() const { return (down & KEY_B) != 0; } // menus: cancel / close
    bool attackDown() const;
    bool attackHeld() const;
    void suppressAttack(); // ignore this press (the press that closed an overlay must not fire a weapon)
    bool dodgeDown() const;
    bool nextSlotDown() const;
    bool prevSlotDown() const;
    bool dropDown() const;
    bool mapDown() const;
    bool pauseDown() const { return (down & KEY_START) != 0; }

    // Names of the buttons for the on-screen hints of the active scheme
    const char* attackName() const;
    const char* dodgeName() const;

    bool touchInRect(int x, int y, int w, int h) const {
        return touchDown && touchX >= x && touchX < x + w && touchY >= y && touchY < y + h;
    }

private:
    uint32_t attackMask() const;
    int cpadX_ = 0, cpadY_ = 0;     // left stick, y up positive, -156..156
    int cstickX_ = 0, cstickY_ = 0; // right stick, y up positive
    bool isNew3ds_ = false;
    bool cppSeen_ = false;
    bool ready_ = false;
    uint32_t prevHeld_ = 0;
};

extern InputState g_input;
