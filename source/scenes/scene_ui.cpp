#include "scene_ui.hpp"
#include "../core/input.hpp"
#include "../gfx/renderer.hpp"
#include <3ds.h>
#include <cstring>

namespace SceneUi {

void setBackdrop(uint16_t topRgb15, uint16_t subRgb15) {
    Gfx::g_topPal[0] = topRgb15;
    Gfx::g_subPal[0] = subRgb15;
}

void resetBackdrop() {
    Gfx::g_topPal[0] = 0;
    Gfx::g_subPal[0] = 0;
}

int drawWrapped(bool sub, int tx, int ty, int maxCols, int maxLines, const char* text,
                Gfx::TextColor color, bool centered) {
    if (!text || maxCols <= 0) return 0;
    char line[48];
    int lines = 0;
    const char* p = text;
    while (*p && lines < maxLines) {
        while (*p == ' ') p++;
        if (!*p) break;
        // Greedy word wrap
        int len = 0;
        int lastBreak = -1;
        int scan = 0;
        while (p[scan] && scan < maxCols) {
            if (p[scan] == ' ') lastBreak = scan;
            scan++;
        }
        if (!p[scan]) {
            len = scan;
        } else if (p[scan] == ' ') {
            len = scan;
        } else {
            len = lastBreak > 0 ? lastBreak : maxCols;
        }
        if (len > (int)sizeof(line) - 1) len = (int)sizeof(line) - 1;
        std::memcpy(line, p, (size_t)len);
        line[len] = '\0';
        if (centered) {
            int x = tx + (maxCols - len) / 2;
            Gfx::drawText(sub, x, ty + lines, line, color);
        } else {
            Gfx::drawText(sub, tx, ty + lines, line, color);
        }
        lines++;
        p += len;
    }
    return lines;
}

void drawTextRight(bool sub, int rightCol, int ty, const char* text, Gfx::TextColor color) {
    if (!text) return;
    int x = rightCol - (int)std::strlen(text) + 1;
    if (x < 0) x = 0;
    Gfx::drawText(sub, x, ty, text, color);
}

void drawButton(int tx, int ty, int w, const char* label, bool highlighted, Gfx::TextColor normal) {
    Gfx::g_renderer.fillSubRect(tx, ty, w, 3, highlighted ? Gfx::RT_UI_SLOT_SEL : Gfx::RT_UI_SLOT);
    int len = (int)std::strlen(label);
    Gfx::drawText(true, tx + (w - len) / 2, ty + 1, label, highlighted ? Gfx::COL_YELLOW : normal);
}

bool textInput(const char* hint, const char* initial, int maxLen, char* out, size_t outSize, const char* allowed) {
    SwkbdState kb;
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, maxLen);
    swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    swkbdSetHintText(&kb, hint);
    if (initial && initial[0]) swkbdSetInitialText(&kb, initial);
    char raw[96] = {};
    if (swkbdInputText(&kb, raw, sizeof(raw)) != SWKBD_BUTTON_CONFIRM) return false;
    size_t n = 0;
    for (const char* p = raw; *p && n + 1 < outSize && (int)n < maxLen; p++) {
        if (allowed && !std::strchr(allowed, *p)) continue;
        out[n++] = *p;
    }
    out[n] = '\0';
    return n > 0;
}

bool touchInTiles(int tx, int ty, int w, int h) {
    return g_input.touchInRect(tx * 8, ty * 8, w * 8, h * 8);
}

void setSplash(bool on) {
    static bool s_on = false;
    if (s_on == on) return;
    s_on = on;
    Gfx::g_renderer.setSplashMode(on);
}

} // namespace SceneUi
