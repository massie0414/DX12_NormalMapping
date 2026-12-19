#include "Geometry.h"

#include <cmath>

using namespace DirectX;

namespace
{
// 法線 N, 接線 T, 従法線 B から手系 (handedness) を求める
float ComputeHandedness(FXMVECTOR n, FXMVECTOR t, FXMVECTOR b)
{
    return XMVectorGetX(XMVector3Dot(XMVector3Cross(n, t), b)) < 0.0f ? -1.0f : 1.0f;
}
} // namespace

MeshData CreateCube(float halfSize)
{
    // 各面: 法線 n, U 方向 (右) r, V 方向 (下) d
    // cross(r, d) == n となるように選ぶと、(0,0)->(1,0)->(1,1) が外側から見て時計回りになる
    struct Face
    {
        XMFLOAT3 n, r, d;
    };
    const Face faces[6] = {
        { { 1, 0, 0 }, { 0, 0, 1 }, { 0, -1, 0 } },  // +X
        { { -1, 0, 0 }, { 0, 0, -1 }, { 0, -1, 0 } }, // -X
        { { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, -1 } },  // +Y
        { { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },  // -Y
        { { 0, 0, 1 }, { -1, 0, 0 }, { 0, -1, 0 } }, // +Z
        { { 0, 0, -1 }, { 1, 0, 0 }, { 0, -1, 0 } }, // -Z
    };

    const float corners[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };

    MeshData mesh;
    for (const Face& f : faces)
    {
        const XMVECTOR n = XMLoadFloat3(&f.n);
        const XMVECTOR r = XMLoadFloat3(&f.r);
        const XMVECTOR d = XMLoadFloat3(&f.d);
        const float w = ComputeHandedness(n, r, d);

        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        for (const auto& c : corners)
        {
            const XMVECTOR p = (n + r * (c[0] * 2.0f - 1.0f) + d * (c[1] * 2.0f - 1.0f)) * halfSize;

            Vertex v{};
            XMStoreFloat3(&v.position, p);
            v.normal  = f.n;
            v.tangent = XMFLOAT4(f.r.x, f.r.y, f.r.z, w);
            v.uv      = XMFLOAT2(c[0], c[1]);
            mesh.vertices.push_back(v);
        }

        mesh.indices.insert(mesh.indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
    }
    return mesh;
}

MeshData CreateSphere(float radius, uint32_t slices, uint32_t stacks)
{
    MeshData mesh;
    mesh.vertices.reserve(static_cast<size_t>(slices + 1) * (stacks + 1));

    for (uint32_t j = 0; j <= stacks; ++j)
    {
        const float v     = static_cast<float>(j) / stacks;
        const float theta = v * XM_PI; // 0 = 北極, PI = 南極
        const float st    = std::sin(theta);
        const float ct    = std::cos(theta);

        for (uint32_t i = 0; i <= slices; ++i)
        {
            const float u   = static_cast<float>(i) / slices;
            const float phi = u * XM_2PI;
            const float sp  = std::sin(phi);
            const float cp  = std::cos(phi);

            const XMFLOAT3 n(st * cp, ct, st * sp);
            // T = dP/du, B = dP/dv (どちらも正規化した方向)
            const XMFLOAT3 t(-sp, 0.0f, cp);
            const XMFLOAT3 b(ct * cp, -st, ct * sp);

            const float w = ComputeHandedness(XMLoadFloat3(&n), XMLoadFloat3(&t), XMLoadFloat3(&b));

            Vertex vert{};
            vert.position = XMFLOAT3(n.x * radius, n.y * radius, n.z * radius);
            vert.normal   = n;
            vert.tangent  = XMFLOAT4(t.x, t.y, t.z, w);
            vert.uv       = XMFLOAT2(u, v);
            mesh.vertices.push_back(vert);
        }
    }

    const uint32_t ring = slices + 1;
    for (uint32_t j = 0; j < stacks; ++j)
    {
        for (uint32_t i = 0; i < slices; ++i)
        {
            const uint32_t a = j * ring + i;
            const uint32_t b = a + 1;
            const uint32_t c = a + ring + 1;
            const uint32_t d = a + ring;
            mesh.indices.insert(mesh.indices.end(), { a, b, c, a, c, d });
        }
    }
    return mesh;
}
