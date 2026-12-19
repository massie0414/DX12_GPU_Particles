// App.h
//
// アプリケーション本体。D3D12 デバイス・スワップチェーン・フレームループ・カメラ・入力を管理し、
// GpuParticleSystem (GPU パーティクル) と PostProcess (ブルーム / トーンマップ) を呼び出す。

#pragma once

#include "D3D12Util.h"
#include "GpuParticleSystem.h"
#include "PostProcess.h"
#include "ShaderShared.h"

#include <DirectXMath.h>
#include <string>

// コマンドライン引数で変えられる設定
struct AppOptions
{
    bool         useWarp         = false;     // --warp       : ソフトウェアラスタライザ (WARP) を使う
    bool         vsync           = true;      // --novsync    : 垂直同期なし
    bool         debugLayer      = false;     // --debug      : D3D12 デバッグレイヤー (Debug ビルドでは常に有効)
    bool         gpuValidation   = false;     // --gbv        : GPU ベースの検証 (とても遅い)
    UINT         width           = 0;         // --width / --height : クライアント領域のサイズ (0 = 自動)
    UINT         height          = 0;
    uint32_t     maxParticles    = 1u << 20;  // --max-particles
    uint32_t     exitAfterFrames = 0;         // --frames N   : N フレーム後に終了 (0 = 終了しない)
    std::wstring screenshotPath;              // --screenshot : 終了直前のフレームを PNG で保存
    std::wstring logPath;                     // --log        : ログをファイルにも出力
};

class App
{
public:
    explicit App(const AppOptions& options);
    ~App();

    App(const App&)            = delete;
    App& operator=(const App&) = delete;

    void Initialize(HWND hwnd);
    bool Frame();      // 1 フレーム進める。false を返したら終了
    void Shutdown();   // GPU の完了を待つ

    void OnResize(UINT width, UINT height);
    void OnKeyDown(WPARAM key);
    void OnMouseButton(int button, bool down, int x, int y);   // button: 0 = 左, 1 = 右
    void OnMouseMove(int x, int y);
    void OnMouseWheel(int delta);

    // 終了コード: 0 = 正常, 2 = D3D12 デバッグレイヤーがエラー / 警告を報告した
    int ExitCode() const { return m_debugMessageCount > 0 ? 2 : 0; }

private:
    static constexpr UINT kFramesInFlight  = 2;   // CPU が先行して記録できるフレーム数
    static constexpr UINT kBackBufferCount = 3;
    static constexpr UINT kTimestampsPerFrame = 4;

    struct FrameResources
    {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12Resource>         constantBuffer;   // UPLOAD ヒープ (常時マップ)
        void*                          constantsMapped = nullptr;
        UINT64                         fenceValue      = 0;
        bool                           statsValid      = false;
    };

    // --- 初期化 ---
    void CreateDevice();
    void CreateCommandObjects();
    void CreateSwapChain();
    void CreateFrameResources();
    void CreateFloorPipeline();
    void CreateSizeDependentResources();

    // --- フレーム ---
    void UpdateScene(float deltaTime);
    void RenderFrame();
    void ReadFrameStats(UINT frameIndex);
    void UpdateWindowTitle(float deltaTime);

    // --- 同期 ---
    void WaitForFenceValue(UINT64 value);
    void WaitForGpu();

    // --- その他 ---
    void DrainDebugMessages();
    void SaveScreenshot(const std::wstring& path);
    std::wstring MakeScreenshotFileName() const;
    void RequestBurstAtScreenPoint(int x, int y);
    DirectX::XMVECTOR CameraPosition() const;

    AppOptions m_options;
    HWND       m_hwnd      = nullptr;
    UINT       m_width     = 0;
    UINT       m_height    = 0;
    bool       m_minimized = false;

    // --- D3D12 の基本オブジェクト ---
    ComPtr<IDXGIFactory6>             m_factory;
    ComPtr<IDXGIAdapter1>             m_adapter;
    ComPtr<ID3D12Device>              m_device;
    ComPtr<ID3D12InfoQueue>           m_infoQueue;
    ComPtr<ID3D12CommandQueue>        m_queue;
    ComPtr<ID3D12GraphicsCommandList> m_commandList;
    ComPtr<IDXGISwapChain3>           m_swapChain;
    bool                              m_tearingSupported = false;

    ComPtr<ID3D12Fence> m_fence;
    HANDLE              m_fenceEvent = nullptr;
    UINT64              m_fenceValue = 0;
    FrameResources      m_frames[kFramesInFlight];
    UINT                m_frameIndex = 0;

    // --- レンダーターゲット ---
    dx::DescriptorHeap     m_rtvHeap;   // [0..2] バックバッファ (sRGB ビュー), [3] HDR シーン
    dx::DescriptorHeap     m_dsvHeap;
    ComPtr<ID3D12Resource> m_backBuffers[kBackBufferCount];
    dx::TrackedResource    m_hdrTarget;
    ComPtr<ID3D12Resource> m_depthBuffer;

    // --- 描画 ---
    ComPtr<ID3D12RootSignature> m_floorRootSignature;
    ComPtr<ID3D12PipelineState> m_floorPso;
    GpuParticleSystem           m_particles;
    PostProcess                 m_postProcess;
    PostProcessSettings         m_postSettings;

    // --- GPU 時間計測 / 統計 ---
    ComPtr<ID3D12QueryHeap> m_queryHeap;
    ComPtr<ID3D12Resource>  m_timestampReadback;
    ComPtr<ID3D12Resource>  m_counterReadback;
    UINT64                  m_timestampFrequency = 1;
    uint32_t                m_statAliveCount     = 0;
    double                  m_statAccumSimMs     = 0.0;
    double                  m_statAccumGpuMs     = 0.0;
    uint32_t                m_statGpuSamples     = 0;
    double                  m_titleTimer         = 0.0;
    uint32_t                m_titleFrames        = 0;
    bool                    m_titleDirty         = true;
    double                  m_lastFps            = 0.0;
    double                  m_lastSimMs          = 0.0;
    double                  m_lastGpuMs          = 0.0;

    // --- スクリーンショット ---
    bool                               m_screenshotThisFrame = false;
    std::wstring                       m_screenshotPath;
    ComPtr<ID3D12Resource>             m_screenshotReadback;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_screenshotFootprint = {};
    UINT64                             m_screenshotTotalBytes = 0;

    // --- デバッグ ---
    uint32_t m_debugMessageCount = 0;

    // --- シーン ---
    shader::FrameConstants m_constants = {};
    LARGE_INTEGER          m_qpcFrequency = {};
    LARGE_INTEGER          m_qpcLast      = {};
    double                 m_time         = 0.0;
    uint64_t               m_frameNumber  = 0;
    uint32_t               m_rngState     = 0x12345678u;

    // カメラ (注視点のまわりを回る)
    DirectX::XMFLOAT3 m_cameraTarget   = { 0.0f, 1.5f, 0.0f };
    float             m_cameraYaw      = 0.55f;
    float             m_cameraPitch    = 0.28f;
    float             m_cameraDistance = 13.0f;
    bool              m_dragging       = false;
    int               m_lastMouseX     = 0;
    int               m_lastMouseY     = 0;

    // エミッター (火花の発生源)
    DirectX::XMFLOAT3 m_emitterPosition = {};
    float             m_emitterPhase    = 0.0f;
    bool              m_emitterMoving   = true;
    int               m_emitRateIndex   = 0;
    double            m_emitAccumulator = 0.0;

    // バースト (爆発)
    bool              m_burstRequested = false;
    DirectX::XMFLOAT3 m_burstPosition  = {};

    // 状態
    bool m_paused         = false;
    bool m_gravityEnabled = true;
    bool m_resetRequested = true;   // 最初のフレームでデッドリストを初期化する
    bool m_vsync          = true;
};
