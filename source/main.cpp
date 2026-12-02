#include <3ds.h>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include "core/input.hpp"
#include "core/save.hpp"
#include "core/audio.hpp"
#include "net/net.hpp"
#include "gfx/fx.hpp"
#include "gfx/renderer.hpp"
#include "scenes/scenes.hpp"

int main(int argc, char* argv[]) {
    romfsInit();
    gfxInitDefault();
    osSetSpeedupEnable(true); // full speed on the New 3DS, ignored elsewhere

    g_input.init();
    g_save.init();
    Net::g_net.loadSettings();
    Fx::load();
    g_audio.init();
    if (!Gfx::g_renderer.init()) {
        // Without graphics there is nothing to show: report on the console and wait for HOME
        consoleInit(GFX_TOP, nullptr);
        std::printf("Glimmerdeep could not start the renderer.\n");
        while (aptMainLoop()) {
            hidScanInput();
            gfxFlushBuffers();
            gfxSwapBuffers();
            gspWaitForVBlank();
        }
        gfxExit();
        return 1;
    }
    std::srand((unsigned)std::time(nullptr));

    g_scenes.start(SceneId::menu);

    while (aptMainLoop()) {
        g_input.update();
        g_audio.update();
        Net::g_net.update();
        g_scenes.update();
        g_scenes.render();
    }

    g_save.persist();
    Net::g_net.shutdown();
    g_audio.shutdown();
    Gfx::g_renderer.shutdown();
    g_input.shutdown();
    gfxExit();
    romfsExit();
    return 0;
}
