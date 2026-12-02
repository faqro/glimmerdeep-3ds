#pragma once
#include "texture.hpp"
#include <cstdint>

// Software tile layers. The user interface and the text of the game are built from 8x8 tiles (4 bits per pixel, 16 palettes of 16
// colours, 15-bit colour) exactly like the original handheld's background layers. Each layer is rasterised into a texture whenever its
// map, tile graphics or palette change, and the GPU draws that texture.
// 15-bit colour of the original hardware (5 bits per channel, red in the low bits)
inline constexpr uint16_t RGB15(int r, int g, int b) { return (uint16_t)(r | (g << 5) | (b << 10)); }
inline constexpr uint16_t TILE_PALETTE(int p) { return (uint16_t)(p << 12); }

namespace Gfx {

inline constexpr int TILE_BANK = 1024; // tiles per layer
inline constexpr int PAL_SIZE = 256;

// Palette RAM of a screen: shared by every layer of that screen; entry 0 is the backdrop colour
extern uint16_t g_topPal[PAL_SIZE];
extern uint16_t g_subPal[PAL_SIZE];

class TileLayer {
public:
    bool init(int cols, int rows, uint16_t* palette);
    int cols() const { return cols_; }
    int rows() const { return rows_; }
    uint16_t* map() { return map_; }
    uint16_t* gfx() { return gfx_; }
    // Re-rasterises the texture when something changed
    void update();
    void draw(int x, int y);

private:
    int cols_ = 0, rows_ = 0;
    int texW_ = 0, texH_ = 0;
    uint16_t* map_ = nullptr;
    uint16_t* gfx_ = nullptr;
    uint16_t* pal_ = nullptr;
    C3D_Tex tex_{};
    Tex3DS_SubTexture sub_{};
    uint32_t sig_ = 0;
    bool valid_ = false;
};

extern TileLayer g_topText; // 50x30: text and HUD above the top screen's sprites
extern TileLayer g_subText; // 32x24: text of the bottom screen
extern TileLayer g_subUi;   // 32x24: panels, buttons and map cells below the bottom screen's text

bool initTileLayers();

} // namespace Gfx
