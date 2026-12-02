#pragma once
#include <3ds.h>
#include <citro2d.h>
#include <cstdint>
#include <cstddef>

// Shared helpers for building textures that the GPU reads.
//
// Textures are RGBA8 and Morton swizzled in 8x8 blocks, with the image stored top row first (sub-texture coordinates then run from
// v = 1 at the top row down to v = 0 at the bottom row, see makeSubTex).
namespace Gfx {

// 32-bit texel as it sits in RGBA8 texture memory (R in the most significant byte)
constexpr uint32_t texel(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return (r << 24) | (g << 16) | (b << 8) | a; }

// Original 15-bit colours (5 bits per channel, red in the low bits) as opaque texels
inline uint32_t texelFromRgb15(uint16_t c) {
    const uint32_t r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    return texel((r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2), 255);
}
constexpr uint32_t texelFromRgb24(uint32_t rgb, uint32_t a = 255) { return texel((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a); }

// Offset of pixel (x, y) (both 0..7) inside a swizzled 8x8 block
inline uint32_t blockOffset(uint32_t x, uint32_t y) {
    static const struct Table {
        uint8_t v[64];
        Table() {
            for (uint32_t yy = 0; yy < 8; yy++)
                for (uint32_t xx = 0; xx < 8; xx++) {
                    uint32_t m = 0;
                    for (uint32_t b = 0; b < 3; b++) m |= (((xx >> b) & 1) << (2 * b)) | (((yy >> b) & 1) << (2 * b + 1));
                    v[yy * 8 + xx] = (uint8_t)m;
                }
        }
    } t;
    return t.v[y * 8 + x];
}

// Texture memory index of image pixel (x, y) in a texW x texH texture
inline uint32_t texelIndex(int texW, int texH, int x, int y) {
    const int fy = y;
    return (uint32_t)(((fy >> 3) * (texW >> 3) + (x >> 3)) * 64) + blockOffset((uint32_t)(x & 7), (uint32_t)(fy & 7));
}

bool createTexture(C3D_Tex& tex, int w, int h);
// Copies a w x h image (row-major, top row first) into a texture of the same size
void uploadImage(C3D_Tex& tex, const uint32_t* image, int w, int h);

// Sub-texture for the pixel rectangle (x, y, w, h) of a texW x texH texture created with createTexture
void makeSubTex(Tex3DS_SubTexture& st, int texW, int texH, int x, int y, int w, int h);

} // namespace Gfx
