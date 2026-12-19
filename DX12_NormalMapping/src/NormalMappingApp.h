#pragma once

#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdint>
#include <vector>

struct MeshData;
struct TextureMip;

// DirectX 12 で法線マッピングを行うサンプルアプリケーション
class NormalMappingApp
{
public:
    static constexpr UINT FrameCount  = 2; // ダブルバッファリング
    static constexpr UINT ObjectCount = 2; // 立方体 + 球

    NormalMappingApp(HWND hwnd, UINT width, UINT height);
    ~NormalMappingApp();

    NormalMappingApp(const NormalMappingApp&)            = delete;
    NormalMappingApp& operator=(const NormalMappingApp&) = delete;

    void Tick();
    void OnResize(UINT width, UINT height);
    void OnKeyDown(WPARAM key);
    void OnMouseDown(int x, int y);
    void OnMouseUp();
    void OnMouseMove(int x, int y);
    void OnMouseWheel(int delta);

private:
    struct GpuMesh
    {
        Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer;
        Microsoft::WRL::ComPtr<ID3D12Resource> indexBuffer;
        D3D12_VERTEX_BUFFER_VIEW               vbv{};
        D3D12_INDEX_BUFFER_VIEW                ibv{};
        UINT                                   indexCount = 0;
    };

    void CreateDeviceAndQueue();
    void CreateSwapChain();
    void CreateDescriptorHeaps();
    void CreateCommandObjects();
    void CreateRootSignatureAndPipeline();
    void CreateSizeDependentResources();
    void CreateConstantBuffer();
    void UploadStaticResources();

    GpuMesh                                CreateMesh(const MeshData& mesh);
    Microsoft::WRL::ComPtr<ID3D12Resource> CreateTexture(const std::vector<TextureMip>& mips, DXGI_FORMAT format);
    Microsoft::WRL::ComPtr<ID3D12Resource> CreateUploadBuffer(UINT64 size);

    void Update(float dt);
    void Render();
    void WaitForGpu();
    void MoveToNextFrame();
    void UpdateWindowTitle();

    HWND m_hwnd;
    UINT m_width;
    UINT m_height;
    bool m_minimized = false;

    Microsoft::WRL::ComPtr<IDXGIFactory4>             m_factory;
    Microsoft::WRL::ComPtr<ID3D12Device>              m_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue>        m_commandQueue;
    Microsoft::WRL::ComPtr<IDXGISwapChain3>           m_swapChain;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>      m_rtvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>      m_dsvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>      m_srvHeap;
    UINT                                              m_rtvDescriptorSize = 0;
    Microsoft::WRL::ComPtr<ID3D12Resource>            m_renderTargets[FrameCount];
    Microsoft::WRL::ComPtr<ID3D12Resource>            m_depthBuffer;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    m_commandAllocators[FrameCount];
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_commandList;

    Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
    UINT64                              m_fenceValues[FrameCount] = {};
    HANDLE                              m_fenceEvent = nullptr;
    UINT                                m_frameIndex = 0;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipelineState;

    GpuMesh                                m_cube;
    GpuMesh                                m_sphere;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_albedoTexture;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_normalTexture;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_constantBuffer;
    uint8_t*                               m_constantBufferMapped = nullptr;

    // 初期化時のアップロード用 (転送完了後に解放)
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_pendingUploads;

    // シーンの状態
    UINT  m_mode           = 0;
    float m_normalStrength = 1.0f;
    bool  m_paused         = false;
    float m_objectAngle    = 0.0f;
    float m_lightAngle     = 0.0f;
    float m_cameraYaw      = 0.0f;
    float m_cameraPitch    = 0.3f;
    float m_cameraDistance = 6.0f;
    bool  m_dragging       = false;
    int   m_lastMouseX     = 0;
    int   m_lastMouseY     = 0;

    std::chrono::steady_clock::time_point m_lastTime;
    float                                 m_fpsTimer  = 0.0f;
    UINT                                  m_fpsFrames = 0;
    float                                 m_fps       = 0.0f;
};
