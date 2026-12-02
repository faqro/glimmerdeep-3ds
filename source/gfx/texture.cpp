#include "texture.hpp"
#include <cstring>

namespace Gfx {

bool createTexture(C3D_Tex& tex, int w, int h) {
    if (!C3D_TexInit(&tex, (u16)w, (u16)h, GPU_RGBA8)) return false;
    std::memset(tex.data, 0, (size_t)w * h * 4);
    C3D_TexSetFilter(&tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    return true;
}

void uploadImage(C3D_Tex& tex, const uint32_t* image, int w, int h) {
    uint32_t* dst = static_cast<uint32_t*>(tex.data);
    for (int y = 0; y < h; y++) {
        const uint32_t* row = image + (size_t)y * w;
        for (int x = 0; x < w; x++) dst[texelIndex(w, h, x, y)] = row[x];
    }
    C3D_TexFlush(&tex);
}

void makeSubTex(Tex3DS_SubTexture& st, int texW, int texH, int x, int y, int w, int h) {
    st.width = (u16)w;
    st.height = (u16)h;
    st.left = (float)x / texW;
    st.right = (float)(x + w) / texW;
    st.top = 1.0f - (float)y / texH;
    st.bottom = 1.0f - (float)(y + h) / texH;
}

} // namespace Gfx
