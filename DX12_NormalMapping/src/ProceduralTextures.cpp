#include "ProceduralTextures.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr int   kBrickRows    = 8;      // V 方向のレンガ段数
constexpr int   kBrickColumns = 4;      // U 方向のレンガ個数
constexpr float kMortarHalf   = 0.008f; // 目地の半幅 (UV 単位)
constexpr float kBevelWidth   = 0.010f; // レンガの角の丸み幅 (UV 単位)
constexpr float kBumpScale    = 0.012f; // 高さ勾配 -> 法線の傾きへの係数

struct Color
{
    float r, g, b;
};

uint32_t Hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

float Hash01(int x, int y, uint32_t seed)
{
    const uint32_t h = Hash(static_cast<uint32_t>(x) * 0x9E3779B1U ^ Hash(static_cast<uint32_t>(y) + seed));
    return static_cast<float>(h & 0xFFFFFF) / static_cast<float>(0xFFFFFF);
}

float Smoothstep(float e0, float e1, float x)
{
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float Lerp(float a, float b, float t) { return a + (b - a) * t; }

// period でラップするタイル可能なバリューノイズ (u, v は 0..1)
float ValueNoise(float u, float v, int period, uint32_t seed)
{
    const float x  = u * period;
    const float y  = v * period;
    const int   xi = static_cast<int>(std::floor(x));
    const int   yi = static_cast<int>(std::floor(y));
    const float fx = x - xi;
    const float fy = y - yi;

    auto at = [&](int ix, int iy) {
        ix = ((ix % period) + period) % period;
        iy = ((iy % period) + period) % period;
        return Hash01(ix, iy, seed);
    };

    const float sx = fx * fx * (3.0f - 2.0f * fx);
    const float sy = fy * fy * (3.0f - 2.0f * fy);
    const float a  = Lerp(at(xi, yi), at(xi + 1, yi), sx);
    const float b  = Lerp(at(xi, yi + 1), at(xi + 1, yi + 1), sx);
    return Lerp(a, b, sy);
}

float Fbm(float u, float v, int basePeriod, int octaves, uint32_t seed)
{
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    int   period = basePeriod;
    for (int o = 0; o < octaves; ++o)
    {
        sum += amp * ValueNoise(u, v, period, seed + o * 101U);
        norm += amp;
        amp *= 0.5f;
        period *= 2;
    }
    return sum / norm;
}

struct BrickSample
{
    float brickMask; // 1 = レンガ表面, 0 = 目地
    int   row;
    int   column;
};

BrickSample SampleBrick(float u, float v)
{
    const float fy  = v * kBrickRows;
    const int   row = static_cast<int>(std::floor(fy));
    const float ly  = fy - row;

    // 1 段おきに半個分ずらす
    const float fx  = u * kBrickColumns + ((row & 1) ? 0.5f : 0.0f);
    int         col = static_cast<int>(std::floor(fx));
    const float lx  = fx - col;
    col             = ((col % kBrickColumns) + kBrickColumns) % kBrickColumns;

    // レンガの縁までの距離 (UV 単位)
    const float dx = std::min(lx, 1.0f - lx) / kBrickColumns;
    const float dy = std::min(ly, 1.0f - ly) / kBrickRows;
    const float d  = std::min(dx, dy);

    BrickSample s{};
    s.brickMask = Smoothstep(kMortarHalf, kMortarHalf + kBevelWidth, d);
    s.row       = row;
    s.column    = col;
    return s;
}

uint8_t ToByte(float x) { return static_cast<uint8_t>(std::clamp(x, 0.0f, 1.0f) * 255.0f + 0.5f); }

float SrgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float LinearToSrgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }

// 2x2 ボックスフィルタでミップチェーンを作る
std::vector<TextureMip> BuildMipChain(TextureMip base, bool isNormalMap)
{
    std::vector<TextureMip> chain;
    chain.push_back(std::move(base));

    while (chain.back().width > 1 || chain.back().height > 1)
    {
        const TextureMip& src = chain.back();
        TextureMip        dst;
        dst.width  = std::max(1u, src.width / 2);
        dst.height = std::max(1u, src.height / 2);
        dst.rgba.resize(static_cast<size_t>(dst.width) * dst.height * 4);

        for (uint32_t y = 0; y < dst.height; ++y)
        {
            for (uint32_t x = 0; x < dst.width; ++x)
            {
                float acc[4] = {};
                for (uint32_t sy = 0; sy < 2; ++sy)
                {
                    for (uint32_t sx = 0; sx < 2; ++sx)
                    {
                        const uint32_t ix = std::min(x * 2 + sx, src.width - 1);
                        const uint32_t iy = std::min(y * 2 + sy, src.height - 1);
                        const uint8_t* p  = &src.rgba[(static_cast<size_t>(iy) * src.width + ix) * 4];
                        for (int c = 0; c < 4; ++c)
                        {
                            const float f = p[c] / 255.0f;
                            if (isNormalMap)
                                acc[c] += (c < 3) ? f * 2.0f - 1.0f : f;
                            else
                                acc[c] += (c < 3) ? SrgbToLinear(f) : f;
                        }
                    }
                }

                uint8_t* out = &dst.rgba[(static_cast<size_t>(y) * dst.width + x) * 4];
                if (isNormalMap)
                {
                    // 平均した法線を再正規化
                    float len = std::sqrt(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
                    if (len < 1e-6f)
                    {
                        acc[0] = acc[1] = 0.0f;
                        acc[2] = len = 1.0f;
                    }
                    for (int c = 0; c < 3; ++c)
                        out[c] = ToByte(acc[c] / len * 0.5f + 0.5f);
                }
                else
                {
                    for (int c = 0; c < 3; ++c)
                        out[c] = ToByte(LinearToSrgb(acc[c] / 4.0f));
                }
                out[3] = ToByte(acc[3] / 4.0f);
            }
        }
        chain.push_back(std::move(dst));
    }
    return chain;
}
} // namespace

ProceduralTextureSet GenerateBrickTextures(uint32_t size)
{
    const size_t texelCount = static_cast<size_t>(size) * size;

    std::vector<float> height(texelCount);
    TextureMip         albedo;
    albedo.width  = size;
    albedo.height = size;
    albedo.rgba.resize(texelCount * 4);

    const Color mortarColor = { 0.62f, 0.60f, 0.56f };

    for (uint32_t y = 0; y < size; ++y)
    {
        for (uint32_t x = 0; x < size; ++x)
        {
            const float u = (x + 0.5f) / size;
            const float v = (y + 0.5f) / size;

            const BrickSample brick  = SampleBrick(u, v);
            const float       coarse = Fbm(u, v, 16, 4, 7);  // レンガ表面の大きな凹凸
            const float       fine   = Fbm(u, v, 64, 3, 23); // 細かいザラつき

            // 高さマップ (0..1)
            const float brickH  = 0.80f + 0.14f * coarse + 0.06f * fine;
            const float mortarH = 0.10f + 0.10f * fine;
            height[static_cast<size_t>(y) * size + x] = Lerp(mortarH, brickH, brick.brickMask);

            // レンガごとに色を少し変える
            const float tint = Hash01(brick.row, brick.column, 1234);
            const Color brickColor = {
                Lerp(0.50f, 0.66f, tint),
                Lerp(0.20f, 0.28f, tint),
                Lerp(0.13f, 0.17f, tint),
            };
            const float shade = 0.80f + 0.35f * coarse * fine + 0.1f * fine;

            uint8_t* p = &albedo.rgba[(static_cast<size_t>(y) * size + x) * 4];
            p[0] = ToByte(Lerp(mortarColor.r, brickColor.r, brick.brickMask) * shade);
            p[1] = ToByte(Lerp(mortarColor.g, brickColor.g, brick.brickMask) * shade);
            p[2] = ToByte(Lerp(mortarColor.b, brickColor.b, brick.brickMask) * shade);
            p[3] = 255;
        }
    }

    // 高さマップの中央差分から接線空間の法線を求める
    TextureMip normal;
    normal.width  = size;
    normal.height = size;
    normal.rgba.resize(texelCount * 4);

    auto h = [&](int x, int y) {
        x = (x + size) % size;
        y = (y + size) % size;
        return height[static_cast<size_t>(y) * size + x];
    };

    for (int y = 0; y < static_cast<int>(size); ++y)
    {
        for (int x = 0; x < static_cast<int>(size); ++x)
        {
            // UV 単位あたりの勾配
            const float dhdu = (h(x + 1, y) - h(x - 1, y)) * size * 0.5f;
            const float dhdv = (h(x, y + 1) - h(x, y - 1)) * size * 0.5f;

            float nx = -dhdu * kBumpScale;
            float ny = -dhdv * kBumpScale;
            float nz = 1.0f;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            nx /= len;
            ny /= len;
            nz /= len;

            uint8_t* p = &normal.rgba[(static_cast<size_t>(y) * size + x) * 4];
            p[0] = ToByte(nx * 0.5f + 0.5f);
            p[1] = ToByte(ny * 0.5f + 0.5f);
            p[2] = ToByte(nz * 0.5f + 0.5f);
            p[3] = 255;
        }
    }

    ProceduralTextureSet set;
    set.albedo = BuildMipChain(std::move(albedo), false);
    set.normal = BuildMipChain(std::move(normal), true);
    return set;
}
