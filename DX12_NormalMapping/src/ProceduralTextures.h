#pragma once

#include <cstdint>
#include <vector>

// RGBA8 の 1 ミップレベル分の画像
struct TextureMip
{
    uint32_t             width  = 0;
    uint32_t             height = 0;
    std::vector<uint8_t> rgba;
};

struct ProceduralTextureSet
{
    std::vector<TextureMip> albedo; // sRGB カラー (ミップチェーン)
    std::vector<TextureMip> normal; // 接線空間法線マップ (ミップチェーン)
};

// レンガ模様のアルベドと法線マップをプログラムで生成する。
// 外部アセット不要でサンプルを動かすため。
//   法線マップの軸: X = +U, Y = +V (テクスチャ下方向), Z = 面の外側
ProceduralTextureSet GenerateBrickTextures(uint32_t size);
