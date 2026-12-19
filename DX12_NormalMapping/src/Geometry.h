#pragma once

#include <DirectXMath.h>
#include <cstdint>
#include <vector>

// 頂点フォーマット
//   tangent.xyz : 接線 (テクスチャの +U 方向)
//   tangent.w   : 従法線の向き (B = cross(N, T) * w)
struct Vertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
    DirectX::XMFLOAT4 tangent;
    DirectX::XMFLOAT2 uv;
};

struct MeshData
{
    std::vector<Vertex>   vertices;
    std::vector<uint32_t> indices;
};

// 各面に 0..1 の UV を持つ立方体
MeshData CreateCube(float halfSize);

// UV 球 (U = 経度, V = 緯度)
MeshData CreateSphere(float radius, uint32_t slices, uint32_t stacks);
