#pragma once

// Screen geometry of the 3DS. The original handheld screens were 256x192; the non-gameplay scenes and the touch UI keep that
// layout and are centred on the larger screens, while the gameplay view uses the full top screen.
namespace Gfx {

inline constexpr int TOP_W = 400;
inline constexpr int TOP_H = 240;
inline constexpr int SUB_W = 320;
inline constexpr int SUB_H = 240;

// Original 256x192 canvas
inline constexpr int DS_W = 256;
inline constexpr int DS_H = 192;

// Offset of the 256x192 canvas on each screen
inline constexpr int TOP_CANVAS_X = (TOP_W - DS_W) / 2;
inline constexpr int TOP_CANVAS_Y = (TOP_H - DS_H) / 2;
inline constexpr int SUB_CANVAS_X = (SUB_W - DS_W) / 2;
inline constexpr int SUB_CANVAS_Y = (SUB_H - DS_H) / 2;

// 8x8 text/tile grids
inline constexpr int TOP_COLS = TOP_W / 8;
inline constexpr int TOP_ROWS = TOP_H / 8;
inline constexpr int SUB_COLS = SUB_W / 8;
inline constexpr int SUB_ROWS = SUB_H / 8;

} // namespace Gfx
