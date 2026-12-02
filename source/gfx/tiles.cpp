#include "tiles.hpp"
#include "layout.hpp"
#include <cstdlib>
#include <cstring>

namespace Gfx {

uint16_t g_topPal[PAL_SIZE];
uint16_t g_subPal[PAL_SIZE];

TileLayer g_topText;
TileLayer g_subText;
TileLayer g_subUi;

namespace {
int pow2AtLeast(int v) {
    int p = 8;
    while (p < v) p <<= 1;
    return p;
}
} // namespace

bool TileLayer::init(int cols, int rows, uint16_t* palette) {
    cols_ = cols;
    rows_ = rows;
    pal_ = palette;
    texW_ = pow2AtLeast(cols * 8);
    texH_ = pow2AtLeast(rows * 8);
    map_ = static_cast<uint16_t*>(std::calloc((size_t)cols * rows, sizeof(uint16_t)));
    gfx_ = static_cast<uint16_t*>(std::calloc((size_t)TILE_BANK * 16, sizeof(uint16_t)));
    if (!map_ || !gfx_ || !createTexture(tex_, texW_, texH_)) return false;
    makeSubTex(sub_, texW_, texH_, 0, 0, cols * 8, rows * 8);
    valid_ = false;
    return true;
}

void TileLayer::update() {
    // Cheap change detection over everything that influences the picture
    uint32_t sig = 2166136261u;
    const int n = cols_ * rows_;
    for (int i = 0; i < n; i++) {
        const uint16_t v = map_[i];
        sig = (sig ^ v) * 16777619u;
        if (v & 0x3FF) {
            const uint16_t* g = gfx_ + (v & 0x3FF) * 16;
            for (int k = 0; k < 16; k++) sig = (sig ^ g[k]) * 16777619u;
        }
    }
    for (int i = 0; i < PAL_SIZE; i++) sig = (sig ^ pal_[i]) * 16777619u;
    if (valid_ && sig == sig_) return;
    sig_ = sig;
    valid_ = true;

    uint32_t colors[PAL_SIZE];
    for (int i = 0; i < PAL_SIZE; i++) colors[i] = texelFromRgb15(pal_[i]);

    uint32_t* out = static_cast<uint32_t*>(tex_.data);
    std::memset(out, 0, (size_t)texW_ * texH_ * 4);
    const int blocksPerRow = texW_ >> 3;
    for (int ty = 0; ty < rows_; ty++) {
        for (int tx = 0; tx < cols_; tx++) {
            const uint16_t v = map_[ty * cols_ + tx];
            const int tile = v & 0x3FF;
            if (tile == 0) continue; // tile 0 is blank in every bank
            const uint16_t* g = gfx_ + tile * 16;
            const uint32_t* palRow = colors + ((v >> 12) & 15) * 16;
            uint32_t* block = out + (size_t)(ty * blocksPerRow + tx) * 64;
            for (int ly = 0; ly < 8; ly++) {
                for (int lx = 0; lx < 8; lx++) {
                    const unsigned nib = (g[ly * 2 + (lx >> 2)] >> ((lx & 3) * 4)) & 0xF;
                    if (nib) block[blockOffset((uint32_t)lx, (uint32_t)ly)] = palRow[nib];
                }
            }
        }
    }
    C3D_TexFlush(&tex_);
}

void TileLayer::draw(int x, int y) {
    C2D_Image img = { &tex_, &sub_ };
    C2D_DrawImageAt(img, (float)x, (float)y, 0.0f, nullptr, 1.0f, 1.0f);
}

bool initTileLayers() {
    return g_topText.init(TOP_COLS, TOP_ROWS, g_topPal) && g_subText.init(DS_W / 8, DS_H / 8, g_subPal) &&
           g_subUi.init(DS_W / 8, DS_H / 8, g_subPal);
}

} // namespace Gfx
