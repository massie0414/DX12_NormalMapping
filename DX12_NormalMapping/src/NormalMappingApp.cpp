#include "NormalMappingApp.h"

#include "Geometry.h"
#include "ProceduralTextures.h"

#include <DirectXMath.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

// fxc がビルド時に生成するシェーダーバイトコード (g_NormalMapVS / g_NormalMapPS)
#include "NormalMapPS.h"
#include "NormalMapVS.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace
{
constexpr DXGI_FORMAT kBackBufferFormat   = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT kRenderTargetFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; // ガンマ補正は RTV で行う
constexpr DXGI_FORMAT kDepthFormat        = DXGI_FORMAT_D32_FLOAT;
constexpr UINT        kTextureSize        = 512;
constexpr UINT64      kConstantBufferStride = 256; // CBV は 256 バイト境界

// HLSL 側 cbuffer ObjectConstants と同じレイアウト
struct ObjectConstants
{
    XMFLOAT4X4 world;
    XMFLOAT4X4 viewProj;
    XMFLOAT4   lightDirWS;
    XMFLOAT4   cameraPosWS;
    XMFLOAT4   lightColor;
    uint32_t   mode;
    float      normalStrength;
    XMFLOAT2   uvScale;
};
static_assert(sizeof(ObjectConstants) <= kConstantBufferStride, "constant buffer too large");

void ThrowIfFailed(HRESULT hr, const char* expr)
{
    if (FAILED(hr))
    {
        char buf[512];
        sprintf_s(buf, "%s\nfailed (HRESULT = 0x%08X)", expr, static_cast<unsigned>(hr));
        throw std::runtime_error(buf);
    }
}
#define CHECK(x) ThrowIfFailed((x), #x)

D3D12_HEAP_PROPERTIES HeapProperties(D3D12_HEAP_TYPE type)
{
    D3D12_HEAP_PROPERTIES p{};
    p.Type             = type;
    p.CreationNodeMask = 1;
    p.VisibleNodeMask  = 1;
    return p;
}

D3D12_RESOURCE_DESC BufferDesc(UINT64 size)
{
    D3D12_RESOURCE_DESC d{};
    d.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width            = size;
    d.Height           = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels        = 1;
    d.Format           = DXGI_FORMAT_UNKNOWN;
    d.SampleDesc.Count = 1;
    d.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return d;
}

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER b{};
    b.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource   = resource;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter  = after;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    return b;
}

const wchar_t* ModeName(UINT mode)
{
    switch (mode)
    {
    case 0: return L"法線マップ ON";
    case 1: return L"法線マップ OFF (頂点法線)";
    case 2: return L"ワールド法線の可視化";
    default: return L"?";
    }
}
} // namespace

// ============================================================================
// 初期化 / 終了
// ============================================================================

NormalMappingApp::NormalMappingApp(HWND hwnd, UINT width, UINT height)
    : m_hwnd(hwnd), m_width(std::max(1u, width)), m_height(std::max(1u, height))
{
    CreateDeviceAndQueue();
    CreateSwapChain();
    CreateDescriptorHeaps();
    CreateCommandObjects();
    CreateRootSignatureAndPipeline();
    CreateConstantBuffer();
    UploadStaticResources();
    CreateSizeDependentResources();

    m_lastTime = std::chrono::steady_clock::now();
    UpdateWindowTitle();
}

NormalMappingApp::~NormalMappingApp()
{
    try
    {
        if (m_commandQueue && m_fence)
            WaitForGpu();
    }
    catch (...)
    {
    }

    if (m_constantBuffer && m_constantBufferMapped)
        m_constantBuffer->Unmap(0, nullptr);
    if (m_fenceEvent)
        CloseHandle(m_fenceEvent);
}

void NormalMappingApp::CreateDeviceAndQueue()
{
    UINT factoryFlags = 0;
#if defined(_DEBUG)
    // デバッグレイヤーを有効化 (Graphics Tools がインストールされている場合)
    {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        {
            debug->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
    }
#endif
    CHECK(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory)));

    // 高性能 GPU を優先してハードウェアアダプターを選ぶ
    ComPtr<IDXGIFactory6> factory6;
    if (SUCCEEDED(m_factory.As(&factory6)))
    {
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                              IID_PPV_ARGS(&adapter)) != DXGI_ERROR_NOT_FOUND;
             ++i)
        {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
                break;
        }
    }

    // 見つからなければ WARP (ソフトウェアラスタライザ) にフォールバック
    if (!m_device)
    {
        ComPtr<IDXGIAdapter> warp;
        CHECK(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
        CHECK(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type  = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    CHECK(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_commandQueue)));
}

void NormalMappingApp::CreateSwapChain()
{
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width            = m_width;
    desc.Height           = m_height;
    desc.Format           = kBackBufferFormat;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage      = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount      = FrameCount;
    desc.SwapEffect       = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling          = DXGI_SCALING_STRETCH;
    desc.AlphaMode        = DXGI_ALPHA_MODE_IGNORE;

    ComPtr<IDXGISwapChain1> swapChain1;
    CHECK(m_factory->CreateSwapChainForHwnd(m_commandQueue.Get(), m_hwnd, &desc, nullptr, nullptr, &swapChain1));
    CHECK(m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER));
    CHECK(swapChain1.As(&m_swapChain));
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
}

void NormalMappingApp::CreateDescriptorHeaps()
{
    D3D12_DESCRIPTOR_HEAP_DESC rtv{};
    rtv.NumDescriptors = FrameCount;
    rtv.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    CHECK(m_device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&m_rtvHeap)));
    m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_DESCRIPTOR_HEAP_DESC dsv{};
    dsv.NumDescriptors = 1;
    dsv.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    CHECK(m_device->CreateDescriptorHeap(&dsv, IID_PPV_ARGS(&m_dsvHeap)));

    // t0: アルベド, t1: 法線マップ
    D3D12_DESCRIPTOR_HEAP_DESC srv{};
    srv.NumDescriptors = 2;
    srv.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srv.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    CHECK(m_device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&m_srvHeap)));
}

void NormalMappingApp::CreateCommandObjects()
{
    for (UINT i = 0; i < FrameCount; ++i)
        CHECK(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_commandAllocators[i])));

    // 初期化時のアップロードに使うため、開いた状態のまま残す
    CHECK(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_commandAllocators[m_frameIndex].Get(), nullptr,
                                      IID_PPV_ARGS(&m_commandList)));

    CHECK(m_device->CreateFence(m_fenceValues[m_frameIndex], D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
    m_fenceValues[m_frameIndex]++;

    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent)
        CHECK(HRESULT_FROM_WIN32(GetLastError()));
}

void NormalMappingApp::CreateRootSignatureAndPipeline()
{
    // ---- ルートシグネチャ ----
    // [0] ルート CBV (b0)  [1] SRV テーブル (t0, t1)  + 静的サンプラー (s0)
    D3D12_DESCRIPTOR_RANGE srvRange{};
    srvRange.RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors                    = 2;
    srvRange.BaseShaderRegister                = 0;
    srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].Descriptor.ShaderRegister = 0;
    params[0].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;

    params[1].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges   = &srvRange;
    params[1].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter           = D3D12_FILTER_ANISOTROPIC;
    sampler.AddressU         = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.AddressV         = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.AddressW         = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.MaxAnisotropy    = 8;
    sampler.ComparisonFunc   = D3D12_COMPARISON_FUNC_NEVER;
    sampler.BorderColor      = D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
    sampler.MaxLOD           = D3D12_FLOAT32_MAX;
    sampler.ShaderRegister   = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters     = _countof(params);
    rsDesc.pParameters       = params;
    rsDesc.NumStaticSamplers = 1;
    rsDesc.pStaticSamplers   = &sampler;
    rsDesc.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> signature, error;
    const HRESULT    hr = D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error);
    if (FAILED(hr))
    {
        if (error)
            OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
        CHECK(hr);
    }
    CHECK(m_device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                        IID_PPV_ARGS(&m_rootSignature)));

    // ---- パイプラインステート ----
    const D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, position), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, normal), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, tangent), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, uv), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = m_rootSignature.Get();
    pso.VS             = { g_NormalMapVS, sizeof(g_NormalMapVS) };
    pso.PS             = { g_NormalMapPS, sizeof(g_NormalMapPS) };

    D3D12_RENDER_TARGET_BLEND_DESC rtBlend{};
    rtBlend.SrcBlend              = D3D12_BLEND_ONE;
    rtBlend.DestBlend             = D3D12_BLEND_ZERO;
    rtBlend.BlendOp               = D3D12_BLEND_OP_ADD;
    rtBlend.SrcBlendAlpha         = D3D12_BLEND_ONE;
    rtBlend.DestBlendAlpha        = D3D12_BLEND_ZERO;
    rtBlend.BlendOpAlpha          = D3D12_BLEND_OP_ADD;
    rtBlend.LogicOp               = D3D12_LOGIC_OP_NOOP;
    rtBlend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    for (auto& rt : pso.BlendState.RenderTarget)
        rt = rtBlend;
    pso.SampleMask = UINT_MAX;

    pso.RasterizerState.FillMode              = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode              = D3D12_CULL_MODE_BACK;
    pso.RasterizerState.FrontCounterClockwise = FALSE; // 時計回りが表
    pso.RasterizerState.DepthClipEnable       = TRUE;

    pso.DepthStencilState.DepthEnable    = TRUE;
    pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pso.DepthStencilState.DepthFunc      = D3D12_COMPARISON_FUNC_LESS;
    pso.DepthStencilState.StencilEnable  = FALSE;
    const D3D12_DEPTH_STENCILOP_DESC stencilOp = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                                                   D3D12_COMPARISON_FUNC_ALWAYS };
    pso.DepthStencilState.FrontFace = stencilOp;
    pso.DepthStencilState.BackFace  = stencilOp;

    pso.InputLayout           = { inputLayout, _countof(inputLayout) };
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets      = 1;
    pso.RTVFormats[0]         = kRenderTargetFormat;
    pso.DSVFormat             = kDepthFormat;
    pso.SampleDesc.Count      = 1;

    CHECK(m_device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_pipelineState)));
}

void NormalMappingApp::CreateConstantBuffer()
{
    // フレームごと・オブジェクトごとに 256 バイトずつ確保し、常時マップしておく
    const UINT64 size = kConstantBufferStride * ObjectCount * FrameCount;
    m_constantBuffer  = CreateUploadBuffer(size);

    const D3D12_RANGE noRead{ 0, 0 };
    CHECK(m_constantBuffer->Map(0, &noRead, reinterpret_cast<void**>(&m_constantBufferMapped)));
}

ComPtr<ID3D12Resource> NormalMappingApp::CreateUploadBuffer(UINT64 size)
{
    const D3D12_HEAP_PROPERTIES heap = HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
    const D3D12_RESOURCE_DESC   desc = BufferDesc(size);

    ComPtr<ID3D12Resource> buffer;
    CHECK(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                            IID_PPV_ARGS(&buffer)));
    return buffer;
}

NormalMappingApp::GpuMesh NormalMappingApp::CreateMesh(const MeshData& mesh)
{
    GpuMesh gpu;
    const UINT64 vbSize = sizeof(Vertex) * mesh.vertices.size();
    const UINT64 ibSize = sizeof(uint32_t) * mesh.indices.size();

    // アップロードヒープに頂点とインデックスをまとめて書き込む
    ComPtr<ID3D12Resource> upload = CreateUploadBuffer(vbSize + ibSize);
    uint8_t*               mapped = nullptr;
    const D3D12_RANGE      noRead{ 0, 0 };
    CHECK(upload->Map(0, &noRead, reinterpret_cast<void**>(&mapped)));
    std::memcpy(mapped, mesh.vertices.data(), vbSize);
    std::memcpy(mapped + vbSize, mesh.indices.data(), ibSize);
    upload->Unmap(0, nullptr);

    // デフォルトヒープ (GPU 専用メモリ) を作成してコピー
    const D3D12_HEAP_PROPERTIES heap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
    const D3D12_RESOURCE_DESC   vbDesc = BufferDesc(vbSize);
    const D3D12_RESOURCE_DESC   ibDesc = BufferDesc(ibSize);
    CHECK(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &vbDesc, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                            IID_PPV_ARGS(&gpu.vertexBuffer)));
    CHECK(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &ibDesc, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                            IID_PPV_ARGS(&gpu.indexBuffer)));

    // バッファは COMMON から COPY_DEST へ暗黙的に昇格する
    m_commandList->CopyBufferRegion(gpu.vertexBuffer.Get(), 0, upload.Get(), 0, vbSize);
    m_commandList->CopyBufferRegion(gpu.indexBuffer.Get(), 0, upload.Get(), vbSize, ibSize);

    const D3D12_RESOURCE_BARRIER barriers[] = {
        Transition(gpu.vertexBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER),
        Transition(gpu.indexBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_INDEX_BUFFER),
    };
    m_commandList->ResourceBarrier(_countof(barriers), barriers);

    gpu.vbv.BufferLocation = gpu.vertexBuffer->GetGPUVirtualAddress();
    gpu.vbv.SizeInBytes    = static_cast<UINT>(vbSize);
    gpu.vbv.StrideInBytes  = sizeof(Vertex);
    gpu.ibv.BufferLocation = gpu.indexBuffer->GetGPUVirtualAddress();
    gpu.ibv.SizeInBytes    = static_cast<UINT>(ibSize);
    gpu.ibv.Format         = DXGI_FORMAT_R32_UINT;
    gpu.indexCount         = static_cast<UINT>(mesh.indices.size());

    m_pendingUploads.push_back(upload);
    return gpu;
}

ComPtr<ID3D12Resource> NormalMappingApp::CreateTexture(const std::vector<TextureMip>& mips, DXGI_FORMAT format)
{
    const UINT mipCount = static_cast<UINT>(mips.size());

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width            = mips[0].width;
    desc.Height           = mips[0].height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels        = static_cast<UINT16>(mipCount);
    desc.Format           = format;
    desc.SampleDesc.Count = 1;
    desc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;

    const D3D12_HEAP_PROPERTIES heap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
    ComPtr<ID3D12Resource>      texture;
    CHECK(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                            IID_PPV_ARGS(&texture)));

    // 各ミップのアップロード用レイアウト (行ピッチは 256 バイト境界) を取得
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(mipCount);
    std::vector<UINT>                               numRows(mipCount);
    std::vector<UINT64>                             rowSizes(mipCount);
    UINT64                                          totalSize = 0;
    m_device->GetCopyableFootprints(&desc, 0, mipCount, 0, footprints.data(), numRows.data(), rowSizes.data(), &totalSize);

    ComPtr<ID3D12Resource> upload = CreateUploadBuffer(totalSize);
    uint8_t*               mapped = nullptr;
    const D3D12_RANGE      noRead{ 0, 0 };
    CHECK(upload->Map(0, &noRead, reinterpret_cast<void**>(&mapped)));
    for (UINT i = 0; i < mipCount; ++i)
    {
        const size_t srcPitch = static_cast<size_t>(mips[i].width) * 4;
        for (UINT y = 0; y < numRows[i]; ++y)
        {
            std::memcpy(mapped + footprints[i].Offset + static_cast<UINT64>(y) * footprints[i].Footprint.RowPitch,
                        mips[i].rgba.data() + y * srcPitch, srcPitch);
        }
    }
    upload->Unmap(0, nullptr);

    for (UINT i = 0; i < mipCount; ++i)
    {
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource        = texture.Get();
        dst.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = i;

        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource       = upload.Get();
        src.Type            = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = footprints[i];

        m_commandList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    const D3D12_RESOURCE_BARRIER barrier =
        Transition(texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    m_commandList->ResourceBarrier(1, &barrier);

    m_pendingUploads.push_back(upload);
    return texture;
}

void NormalMappingApp::UploadStaticResources()
{
    // ---- メッシュ ----
    m_cube   = CreateMesh(CreateCube(0.9f));
    m_sphere = CreateMesh(CreateSphere(1.1f, 64, 32));

    // ---- テクスチャ ----
    const ProceduralTextureSet textures = GenerateBrickTextures(kTextureSize);
    m_albedoTexture = CreateTexture(textures.albedo, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB); // カラーは sRGB
    m_normalTexture = CreateTexture(textures.normal, DXGI_FORMAT_R8G8B8A8_UNORM);      // 法線はリニア

    // ---- SRV ----
    const UINT                  srvSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE handle  = m_srvHeap->GetCPUDescriptorHandleForHeapStart();

    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;

    srv.Format              = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    srv.Texture2D.MipLevels = static_cast<UINT>(textures.albedo.size());
    m_device->CreateShaderResourceView(m_albedoTexture.Get(), &srv, handle);

    handle.ptr += srvSize;
    srv.Format              = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.Texture2D.MipLevels = static_cast<UINT>(textures.normal.size());
    m_device->CreateShaderResourceView(m_normalTexture.Get(), &srv, handle);

    // ---- 転送を実行して完了を待つ ----
    CHECK(m_commandList->Close());
    ID3D12CommandList* lists[] = { m_commandList.Get() };
    m_commandQueue->ExecuteCommandLists(1, lists);
    WaitForGpu();
    m_pendingUploads.clear();
}

void NormalMappingApp::CreateSizeDependentResources()
{
    // ---- バックバッファの RTV ----
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format        = kRenderTargetFormat;
    rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    for (UINT i = 0; i < FrameCount; ++i)
    {
        CHECK(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_renderTargets[i])));
        m_device->CreateRenderTargetView(m_renderTargets[i].Get(), &rtvDesc, rtvHandle);
        rtvHandle.ptr += m_rtvDescriptorSize;
    }

    // ---- 深度バッファ ----
    D3D12_RESOURCE_DESC depthDesc{};
    depthDesc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    depthDesc.Width            = m_width;
    depthDesc.Height           = m_height;
    depthDesc.DepthOrArraySize = 1;
    depthDesc.MipLevels        = 1;
    depthDesc.Format           = kDepthFormat;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    depthDesc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clear{};
    clear.Format               = kDepthFormat;
    clear.DepthStencil.Depth   = 1.0f;
    clear.DepthStencil.Stencil = 0;

    const D3D12_HEAP_PROPERTIES heap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
    CHECK(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &depthDesc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                                            IID_PPV_ARGS(&m_depthBuffer)));

    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format        = kDepthFormat;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    m_device->CreateDepthStencilView(m_depthBuffer.Get(), &dsv, m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
}

// ============================================================================
// フレーム処理
// ============================================================================

void NormalMappingApp::Tick()
{
    const auto  now = std::chrono::steady_clock::now();
    const float dt  = std::min(std::chrono::duration<float>(now - m_lastTime).count(), 0.1f);
    m_lastTime      = now;

    Update(dt);
    if (m_minimized)
        return;
    Render();

    m_fpsTimer += dt;
    ++m_fpsFrames;
    if (m_fpsTimer >= 0.5f)
    {
        m_fps       = m_fpsFrames / m_fpsTimer;
        m_fpsTimer  = 0.0f;
        m_fpsFrames = 0;
        UpdateWindowTitle();
    }
}

void NormalMappingApp::Update(float dt)
{
    if (!m_paused)
    {
        m_objectAngle += dt * 0.4f;
        m_lightAngle += dt * 0.9f;
    }

    // ---- カメラ ----
    const float cp = std::cos(m_cameraPitch);
    const XMVECTOR eye = XMVectorSet(m_cameraDistance * cp * std::sin(m_cameraYaw), m_cameraDistance * std::sin(m_cameraPitch),
                                     -m_cameraDistance * cp * std::cos(m_cameraYaw), 1.0f);
    const XMMATRIX view = XMMatrixLookAtLH(eye, XMVectorZero(), XMVectorSet(0, 1, 0, 0));
    const float    aspect = static_cast<float>(m_width) / static_cast<float>(m_height);
    const XMMATRIX proj   = XMMatrixPerspectiveFovLH(XM_PIDIV4, aspect, 0.1f, 100.0f);
    const XMMATRIX viewProj = view * proj;

    // ---- ライト (オブジェクトの周りを回る平行光源) ----
    const XMVECTOR lightDir =
        XMVector3Normalize(XMVectorSet(std::cos(m_lightAngle), 0.6f, std::sin(m_lightAngle) - 0.6f, 0.0f));

    // ---- オブジェクトごとの定数 ----
    const XMMATRIX worlds[ObjectCount] = {
        XMMatrixRotationY(m_objectAngle) * XMMatrixRotationX(0.45f) * XMMatrixTranslation(-1.6f, 0.0f, 0.0f),
        XMMatrixRotationY(-m_objectAngle * 0.7f) * XMMatrixTranslation(1.6f, 0.0f, 0.0f),
    };
    const XMFLOAT2 uvScales[ObjectCount] = { { 1.0f, 1.0f }, { 4.0f, 2.0f } };

    for (UINT i = 0; i < ObjectCount; ++i)
    {
        ObjectConstants c{};
        // HLSL の既定は列優先 (column_major) なので転置して渡し、シェーダーでは mul(v, M) で掛ける
        XMStoreFloat4x4(&c.world, XMMatrixTranspose(worlds[i]));
        XMStoreFloat4x4(&c.viewProj, XMMatrixTranspose(viewProj));
        XMStoreFloat4(&c.lightDirWS, lightDir);
        XMStoreFloat4(&c.cameraPosWS, eye);
        c.lightColor     = XMFLOAT4(1.0f, 0.96f, 0.88f, 1.0f);
        c.mode           = m_mode;
        c.normalStrength = m_normalStrength;
        c.uvScale        = uvScales[i];

        const UINT64 offset = (static_cast<UINT64>(m_frameIndex) * ObjectCount + i) * kConstantBufferStride;
        std::memcpy(m_constantBufferMapped + offset, &c, sizeof(c));
    }
}

void NormalMappingApp::Render()
{
    ID3D12CommandAllocator* allocator = m_commandAllocators[m_frameIndex].Get();
    CHECK(allocator->Reset());
    CHECK(m_commandList->Reset(allocator, m_pipelineState.Get()));

    ID3D12GraphicsCommandList* cmd = m_commandList.Get();
    cmd->SetGraphicsRootSignature(m_rootSignature.Get());
    ID3D12DescriptorHeap* heaps[] = { m_srvHeap.Get() };
    cmd->SetDescriptorHeaps(1, heaps);

    const D3D12_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f };
    const D3D12_RECT     scissor{ 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
    cmd->RSSetViewports(1, &viewport);
    cmd->RSSetScissorRects(1, &scissor);

    ID3D12Resource* backBuffer = m_renderTargets[m_frameIndex].Get();
    const D3D12_RESOURCE_BARRIER toRT =
        Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd->ResourceBarrier(1, &toRT);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(m_frameIndex) * m_rtvDescriptorSize;
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();

    const float clearColor[4] = { 0.015f, 0.018f, 0.025f, 1.0f };
    cmd->ClearRenderTargetView(rtv, clearColor, 0, nullptr);
    cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    cmd->OMSetRenderTargets(1, &rtv, FALSE, &dsv);

    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->SetGraphicsRootDescriptorTable(1, m_srvHeap->GetGPUDescriptorHandleForHeapStart());

    const GpuMesh* meshes[ObjectCount] = { &m_cube, &m_sphere };
    const D3D12_GPU_VIRTUAL_ADDRESS cbBase = m_constantBuffer->GetGPUVirtualAddress();
    for (UINT i = 0; i < ObjectCount; ++i)
    {
        const UINT64 offset = (static_cast<UINT64>(m_frameIndex) * ObjectCount + i) * kConstantBufferStride;
        cmd->SetGraphicsRootConstantBufferView(0, cbBase + offset);
        cmd->IASetVertexBuffers(0, 1, &meshes[i]->vbv);
        cmd->IASetIndexBuffer(&meshes[i]->ibv);
        cmd->DrawIndexedInstanced(meshes[i]->indexCount, 1, 0, 0, 0);
    }

    const D3D12_RESOURCE_BARRIER toPresent =
        Transition(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    cmd->ResourceBarrier(1, &toPresent);
    CHECK(cmd->Close());

    ID3D12CommandList* lists[] = { cmd };
    m_commandQueue->ExecuteCommandLists(1, lists);
    CHECK(m_swapChain->Present(1, 0));

    MoveToNextFrame();
}

void NormalMappingApp::WaitForGpu()
{
    CHECK(m_commandQueue->Signal(m_fence.Get(), m_fenceValues[m_frameIndex]));
    CHECK(m_fence->SetEventOnCompletion(m_fenceValues[m_frameIndex], m_fenceEvent));
    WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
    m_fenceValues[m_frameIndex]++;
}

void NormalMappingApp::MoveToNextFrame()
{
    const UINT64 currentValue = m_fenceValues[m_frameIndex];
    CHECK(m_commandQueue->Signal(m_fence.Get(), currentValue));

    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

    // 次に使うバックバッファの前回分の描画が終わるまで待つ
    if (m_fence->GetCompletedValue() < m_fenceValues[m_frameIndex])
    {
        CHECK(m_fence->SetEventOnCompletion(m_fenceValues[m_frameIndex], m_fenceEvent));
        WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
    }
    m_fenceValues[m_frameIndex] = currentValue + 1;
}

void NormalMappingApp::OnResize(UINT width, UINT height)
{
    if (width == 0 || height == 0)
    {
        m_minimized = true;
        return;
    }
    m_minimized = false;
    if (width == m_width && height == m_height)
        return;

    WaitForGpu();

    for (UINT i = 0; i < FrameCount; ++i)
    {
        m_renderTargets[i].Reset();
        m_fenceValues[i] = m_fenceValues[m_frameIndex];
    }
    m_depthBuffer.Reset();

    m_width  = width;
    m_height = height;
    CHECK(m_swapChain->ResizeBuffers(FrameCount, m_width, m_height, kBackBufferFormat, 0));
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

    CreateSizeDependentResources();
}

// ============================================================================
// 入力
// ============================================================================

void NormalMappingApp::OnKeyDown(WPARAM key)
{
    switch (key)
    {
    case '1': m_mode = 0; break;
    case '2': m_mode = 1; break;
    case '3': m_mode = 2; break;
    case VK_SPACE: m_mode = (m_mode == 0) ? 1 : 0; break;
    case VK_UP: m_normalStrength = std::min(m_normalStrength + 0.1f, 3.0f); break;
    case VK_DOWN: m_normalStrength = std::max(m_normalStrength - 0.1f, 0.0f); break;
    case 'P': m_paused = !m_paused; break;
    case 'R':
        m_cameraYaw      = 0.0f;
        m_cameraPitch    = 0.3f;
        m_cameraDistance = 6.0f;
        m_normalStrength = 1.0f;
        break;
    case VK_ESCAPE: PostMessageW(m_hwnd, WM_CLOSE, 0, 0); break;
    default: return;
    }
    UpdateWindowTitle();
}

void NormalMappingApp::OnMouseDown(int x, int y)
{
    m_dragging   = true;
    m_lastMouseX = x;
    m_lastMouseY = y;
    SetCapture(m_hwnd);
}

void NormalMappingApp::OnMouseUp()
{
    m_dragging = false;
    ReleaseCapture();
}

void NormalMappingApp::OnMouseMove(int x, int y)
{
    if (!m_dragging)
        return;
    m_cameraYaw -= (x - m_lastMouseX) * 0.008f;
    m_cameraPitch += (y - m_lastMouseY) * 0.008f;
    m_cameraPitch = std::clamp(m_cameraPitch, -1.4f, 1.4f);
    m_lastMouseX  = x;
    m_lastMouseY  = y;
}

void NormalMappingApp::OnMouseWheel(int delta)
{
    m_cameraDistance = std::clamp(m_cameraDistance - delta / 120.0f * 0.4f, 2.5f, 20.0f);
}

void NormalMappingApp::UpdateWindowTitle()
{
    wchar_t title[256];
    swprintf_s(title, L"DX12 Normal Mapping - [%u] %s | 強度 %.1f | %s | %.0f FPS", m_mode + 1, ModeName(m_mode),
               m_normalStrength, m_paused ? L"一時停止中" : L"回転中", m_fps);
    SetWindowTextW(m_hwnd, title);
}
