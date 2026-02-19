// Minimal D3D12 spinning cube with programmatic PIX capture on keypress.
// Press SPACE to trigger a GPU capture (when launched under pixtool).
// The app runs indefinitely until closed.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

// PIX programmatic capture (USE_PIX defined via CMake)
#include <pix3.h>

#include <stdexcept>
#include <string>
#include <cmath>
#include <cstring>

using Microsoft::WRL::ComPtr;

// ---------- helpers -------------------------------------------------------
inline void ThrowIfFailed(HRESULT hr, const char* msg = "")
{
    if (FAILED(hr))
    {
        char buf[256];
        snprintf(buf, sizeof(buf), "D3D12 error: %s (HRESULT 0x%08X)", msg, (unsigned)hr);
        throw std::runtime_error(buf);
    }
}

// ---------- simple math (no external dependency) --------------------------
struct Float4x4 { float m[4][4]; };

static Float4x4 MatIdentity()
{
    Float4x4 r = {};
    r.m[0][0] = r.m[1][1] = r.m[2][2] = r.m[3][3] = 1.0f;
    return r;
}

static Float4x4 MatRotationY(float angle)
{
    float c = cosf(angle), s = sinf(angle);
    Float4x4 r = MatIdentity();
    r.m[0][0] =  c; r.m[0][2] = s;
    r.m[2][0] = -s; r.m[2][2] = c;
    return r;
}

static Float4x4 MatRotationX(float angle)
{
    float c = cosf(angle), s = sinf(angle);
    Float4x4 r = MatIdentity();
    r.m[1][1] =  c; r.m[1][2] = -s;
    r.m[2][1] =  s; r.m[2][2] =  c;
    return r;
}

static Float4x4 MatMul(const Float4x4& a, const Float4x4& b)
{
    Float4x4 r = {};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            for (int k = 0; k < 4; k++)
                r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}

// Left-handed look-at (matches DirectXMath XMMatrixLookAtLH, row-vector convention)
static Float4x4 MatLookAt(float eyeX, float eyeY, float eyeZ,
                           float atX,  float atY,  float atZ,
                           float upX,  float upY,  float upZ)
{
    // z-axis points from eye toward target (left-handed)
    float zx = atX - eyeX, zy = atY - eyeY, zz = atZ - eyeZ;
    float zl = sqrtf(zx*zx + zy*zy + zz*zz);
    zx /= zl; zy /= zl; zz /= zl;
    // x-axis = normalize(cross(up, z))
    float xx = upY*zz - upZ*zy, xy = upZ*zx - upX*zz, xz = upX*zy - upY*zx;
    float xl = sqrtf(xx*xx + xy*xy + xz*xz);
    xx /= xl; xy /= xl; xz /= xl;
    // y-axis = cross(z, x)
    float yx = zy*xz - zz*xy, yy = zz*xx - zx*xz, yz = zx*xy - zy*xx;
    Float4x4 r = {};
    r.m[0][0] = xx; r.m[0][1] = yx; r.m[0][2] = zx;
    r.m[1][0] = xy; r.m[1][1] = yy; r.m[1][2] = zy;
    r.m[2][0] = xz; r.m[2][1] = yz; r.m[2][2] = zz;
    r.m[3][0] = -(xx*eyeX + xy*eyeY + xz*eyeZ);
    r.m[3][1] = -(yx*eyeX + yy*eyeY + yz*eyeZ);
    r.m[3][2] = -(zx*eyeX + zy*eyeY + zz*eyeZ);
    r.m[3][3] = 1.0f;
    return r;
}

static Float4x4 MatPerspective(float fovY, float aspect, float zn, float zf)
{
    float h = 1.0f / tanf(fovY * 0.5f);
    float w = h / aspect;
    Float4x4 r = {};
    r.m[0][0] = w;
    r.m[1][1] = h;
    r.m[2][2] = zf / (zf - zn);
    r.m[2][3] = 1.0f;
    r.m[3][2] = -zn * zf / (zf - zn);
    return r;
}

// ---------- constants -----------------------------------------------------
static constexpr UINT FrameCount     = 2;
static constexpr UINT WindowWidth    = 800;
static constexpr UINT WindowHeight   = 600;

// ---------- globals -------------------------------------------------------
static HWND g_hwnd = nullptr;
static bool g_captureRequested = false;
static bool g_capturing = false;
static int  g_captureFramesLeft = 0;   // frames still to Present before capture finishes
static int  g_captureCount = 0;

// Pipeline objects
static ComPtr<IDXGIFactory4>             g_factory;
static ComPtr<ID3D12Device>              g_device;
static ComPtr<ID3D12CommandQueue>        g_commandQueue;
static ComPtr<IDXGISwapChain3>           g_swapChain;
static ComPtr<ID3D12DescriptorHeap>      g_rtvHeap;
static UINT                              g_rtvDescriptorSize = 0;
static ComPtr<ID3D12Resource>            g_renderTargets[FrameCount];
static ComPtr<ID3D12CommandAllocator>    g_commandAllocator;
static ComPtr<ID3D12GraphicsCommandList> g_commandList;
static ComPtr<ID3D12PipelineState>       g_pipelineState;
static ComPtr<ID3D12RootSignature>       g_rootSignature;

// Depth stencil
static ComPtr<ID3D12DescriptorHeap>      g_dsvHeap;
static ComPtr<ID3D12Resource>            g_depthStencil;

// Sync objects
static ComPtr<ID3D12Fence> g_fence;
static UINT64              g_fenceValue = 0;
static HANDLE              g_fenceEvent = nullptr;

static UINT   g_frameIndex     = 0;
static UINT   g_framesRendered = 0;

// Vertex + Index buffers
static ComPtr<ID3D12Resource>       g_vertexBuffer;
static D3D12_VERTEX_BUFFER_VIEW     g_vertexBufferView = {};
static ComPtr<ID3D12Resource>       g_indexBuffer;
static D3D12_INDEX_BUFFER_VIEW      g_indexBufferView  = {};

// Constant buffer (MVP matrix)
static ComPtr<ID3D12Resource>       g_constantBuffer;
static ComPtr<ID3D12DescriptorHeap> g_cbvHeap;
static UINT8*                       g_cbvDataBegin = nullptr;

struct Vertex   { float position[3]; float color[4]; };
struct CBuffer  { Float4x4 mvp; };

// ---------- shaders -------------------------------------------------------
static const char* g_shaderSource = R"(
cbuffer CB : register(b0) {
    row_major float4x4 mvp;
};

struct PSInput {
    float4 position : SV_POSITION;
    float4 color    : COLOR;
};

PSInput VSMain(float3 position : POSITION, float4 color : COLOR) {
    PSInput result;
    result.position = mul(float4(position, 1.0), mvp);
    result.color    = color;
    return result;
}

float4 PSMain(PSInput input) : SV_TARGET {
    return input.color;
}
)";

// ---------- forward declarations ------------------------------------------
void InitD3D12();
void LoadAssets();
void Render();
void WaitForGpu();
void Cleanup();

// ---------- Window Proc ---------------------------------------------------
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_KEYDOWN:
        if (wp == VK_SPACE && !g_capturing)
        {
            g_captureRequested = true;
        }
        if (wp == VK_ESCAPE)
            PostQuitMessage(0);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------- WinMain -------------------------------------------------------
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int nCmdShow)
{
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance      = hInstance;
    wc.hCursor        = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName  = L"SampleD3D12Class";
    RegisterClassExW(&wc);

    RECT rc = { 0, 0, (LONG)WindowWidth, (LONG)WindowHeight };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Sample D3D12 - Spinning Cube (SPACE=capture, ESC=quit)",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hInstance, nullptr);

    ShowWindow(g_hwnd, nCmdShow);

    try
    {
        InitD3D12();
        LoadAssets();

        MSG msg = {};
        bool running = true;
        while (running)
        {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            {
                if (msg.message == WM_QUIT) { running = false; break; }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!running) break;

            // --- Programmatic PIX capture on SPACE ---
            // Uses PIXGpuCaptureNextFrames which captures full Present-to-Present
            // frames, so PIX UI shows a screenshot thumbnail in the capture file.
            if (g_captureRequested && !g_capturing)
            {
                g_captureRequested = false;
                g_capturing = true;
                g_captureFramesLeft = 3; // render a few frames to ensure capture completes

                // Build a timestamped filename like "sample_d3d12_2026-02-18_153527.wpix"
                wchar_t captureName[MAX_PATH];
                {
                    wchar_t exeName[MAX_PATH] = {};
                    GetModuleFileNameW(nullptr, exeName, MAX_PATH);
                    // Extract base name without extension
                    wchar_t* slash = wcsrchr(exeName, L'\\');
                    wchar_t* base = slash ? slash + 1 : exeName;
                    wchar_t* dot = wcsrchr(base, L'.');
                    if (dot) *dot = L'\0';

                    SYSTEMTIME st;
                    GetLocalTime(&st);
                    swprintf_s(captureName, L"%s_%04d-%02d-%02d_%02d%02d%02d.wpix",
                        base, st.wYear, st.wMonth, st.wDay,
                        st.wHour, st.wMinute, st.wSecond);
                }

                HRESULT hr = PIXGpuCaptureNextFrames(captureName, 1);
                if (SUCCEEDED(hr))
                {
                    SetWindowTextW(g_hwnd, L"[CAPTURING...] Sample D3D12 - Spinning Cube");
                    MessageBeep(MB_ICONINFORMATION);
                    OutputDebugStringA("[PIX] PIXGpuCaptureNextFrames(1) started\n");
                }
                else
                {
                    wchar_t buf[256];
                    swprintf_s(buf, L"PIXGpuCaptureNextFrames failed (0x%08X). Launch via pixtool for captures.", (unsigned)hr);
                    SetWindowTextW(g_hwnd, buf);
                    MessageBeep(MB_ICONERROR);
                    g_capturing = false;
                }
            }

            Render();
            g_framesRendered++;

            // Count down frames after PIXGpuCaptureNextFrames; exit when done
            if (g_capturing)
            {
                g_captureFramesLeft--;
                if (g_captureFramesLeft <= 0)
                {
                    g_captureCount++;
                    wchar_t buf[256];
                    swprintf_s(buf, L"Sample D3D12 - Spinning Cube (captures: %d) SPACE=capture ESC=quit", g_captureCount);
                    SetWindowTextW(g_hwnd, buf);
                    MessageBeep(MB_OK);
                    OutputDebugStringA("[PIX] Programmatic GPU capture completed\n");
                    g_capturing = false;

                    // Auto-exit after first capture so pixtool can save and finish
                    PostQuitMessage(0);
                }
            }
        }

        WaitForGpu();
        Cleanup();
    }
    catch (const std::exception& e)
    {
        MessageBoxA(nullptr, e.what(), "Fatal Error", MB_OK | MB_ICONERROR);
        return 1;
    }
    return 0;
}

// ---------- D3D12 init ----------------------------------------------------
void InitD3D12()
{
#ifdef _DEBUG
    {
        ComPtr<ID3D12Debug> debugController;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
            debugController->EnableDebugLayer();
    }
#endif

    ThrowIfFailed(CreateDXGIFactory1(IID_PPV_ARGS(&g_factory)), "CreateDXGIFactory1");
    ThrowIfFailed(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g_device)), "D3D12CreateDevice");

    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ThrowIfFailed(g_device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g_commandQueue)), "CreateCommandQueue");

    DXGI_SWAP_CHAIN_DESC1 scd = {};
    scd.BufferCount  = FrameCount;
    scd.Width        = WindowWidth;
    scd.Height       = WindowHeight;
    scd.Format       = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.BufferUsage  = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.SwapEffect   = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.SampleDesc   = { 1, 0 };

    ComPtr<IDXGISwapChain1> sc1;
    ThrowIfFailed(g_factory->CreateSwapChainForHwnd(g_commandQueue.Get(), g_hwnd, &scd, nullptr, nullptr, &sc1), "CreateSwapChain");
    ThrowIfFailed(sc1.As(&g_swapChain));
    g_frameIndex = g_swapChain->GetCurrentBackBufferIndex();

    // RTV heap
    {
        D3D12_DESCRIPTOR_HEAP_DESC desc = {};
        desc.NumDescriptors = FrameCount;
        desc.Type  = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        ThrowIfFailed(g_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&g_rtvHeap)), "CreateRTVHeap");
        g_rtvDescriptorSize = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    }

    // RTVs
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
        for (UINT i = 0; i < FrameCount; i++)
        {
            ThrowIfFailed(g_swapChain->GetBuffer(i, IID_PPV_ARGS(&g_renderTargets[i])), "GetBuffer");
            g_device->CreateRenderTargetView(g_renderTargets[i].Get(), nullptr, rtvHandle);
            rtvHandle.ptr += g_rtvDescriptorSize;
        }
    }

    // DSV heap + depth buffer
    {
        D3D12_DESCRIPTOR_HEAP_DESC desc = {};
        desc.NumDescriptors = 1;
        desc.Type  = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        ThrowIfFailed(g_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&g_dsvHeap)), "CreateDSVHeap");

        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width            = WindowWidth;
        rd.Height           = WindowHeight;
        rd.DepthOrArraySize = 1;
        rd.MipLevels        = 1;
        rd.Format           = DXGI_FORMAT_D32_FLOAT;
        rd.SampleDesc.Count = 1;
        rd.Flags            = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

        D3D12_CLEAR_VALUE cv = {};
        cv.Format               = DXGI_FORMAT_D32_FLOAT;
        cv.DepthStencil.Depth   = 1.0f;
        cv.DepthStencil.Stencil = 0;

        ThrowIfFailed(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv, IID_PPV_ARGS(&g_depthStencil)), "CreateDepthStencil");

        g_device->CreateDepthStencilView(g_depthStencil.Get(), nullptr, g_dsvHeap->GetCPUDescriptorHandleForHeapStart());
    }

    // CBV heap (shader-visible)
    {
        D3D12_DESCRIPTOR_HEAP_DESC desc = {};
        desc.NumDescriptors = 1;
        desc.Type  = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        ThrowIfFailed(g_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&g_cbvHeap)), "CreateCBVHeap");
    }

    ThrowIfFailed(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_commandAllocator)), "CreateCommandAllocator");
    ThrowIfFailed(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)), "CreateFence");
    g_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
}

// ---------- assets --------------------------------------------------------
void LoadAssets()
{
    // Root signature: one descriptor table with a CBV
    {
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType          = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
        range.NumDescriptors     = 1;
        range.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER param = {};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges   = &range;
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        D3D12_ROOT_SIGNATURE_DESC desc = {};
        desc.NumParameters = 1;
        desc.pParameters   = &param;
        desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> sig, err;
        ThrowIfFailed(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err), "SerializeRootSignature");
        ThrowIfFailed(g_device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&g_rootSignature)), "CreateRootSignature");
    }

    // Compile shaders
    ComPtr<ID3DBlob> vertexShader, pixelShader;
    {
        UINT flags = 0;
#ifdef _DEBUG
        flags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
        ComPtr<ID3DBlob> err;
        HRESULT hr = D3DCompile(g_shaderSource, strlen(g_shaderSource), "shaders.hlsl", nullptr, nullptr,
            "VSMain", "vs_5_0", flags, 0, &vertexShader, &err);
        if (FAILED(hr)) {
            OutputDebugStringA((const char*)err->GetBufferPointer());
            ThrowIfFailed(hr, "Compile VS");
        }
        hr = D3DCompile(g_shaderSource, strlen(g_shaderSource), "shaders.hlsl", nullptr, nullptr,
            "PSMain", "ps_5_0", flags, 0, &pixelShader, &err);
        if (FAILED(hr)) {
            OutputDebugStringA((const char*)err->GetBufferPointer());
            ThrowIfFailed(hr, "Compile PS");
        }
    }

    // Input layout
    D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,   0,  0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    // PSO
    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
    psoDesc.InputLayout    = { inputLayout, _countof(inputLayout) };
    psoDesc.pRootSignature = g_rootSignature.Get();
    psoDesc.VS = { vertexShader->GetBufferPointer(), vertexShader->GetBufferSize() };
    psoDesc.PS = { pixelShader->GetBufferPointer(),  pixelShader->GetBufferSize()  };
    psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    psoDesc.RasterizerState.FrontCounterClockwise = FALSE;
    psoDesc.RasterizerState.DepthClipEnable = TRUE;
    psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    psoDesc.DepthStencilState.DepthEnable    = TRUE;
    psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    psoDesc.DepthStencilState.DepthFunc      = D3D12_COMPARISON_FUNC_LESS;
    psoDesc.DSVFormat        = DXGI_FORMAT_D32_FLOAT;
    psoDesc.SampleMask       = UINT_MAX;
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0]    = DXGI_FORMAT_R8G8B8A8_UNORM;
    psoDesc.SampleDesc       = { 1, 0 };
    ThrowIfFailed(g_device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&g_pipelineState)), "CreatePSO");

    // Command list
    ThrowIfFailed(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_commandAllocator.Get(), g_pipelineState.Get(), IID_PPV_ARGS(&g_commandList)), "CreateCommandList");
    ThrowIfFailed(g_commandList->Close());

    // --- Cube geometry ---
    // 8 vertices with distinct colors per corner
    Vertex cubeVerts[] = {
        // Front face (z = -0.5)
        { { -0.5f, -0.5f, -0.5f }, { 1, 0, 0, 1 } },  // 0  red
        { {  0.5f, -0.5f, -0.5f }, { 0, 1, 0, 1 } },  // 1  green
        { {  0.5f,  0.5f, -0.5f }, { 0, 0, 1, 1 } },  // 2  blue
        { { -0.5f,  0.5f, -0.5f }, { 1, 1, 0, 1 } },  // 3  yellow
        // Back face (z = +0.5)
        { { -0.5f, -0.5f,  0.5f }, { 1, 0, 1, 1 } },  // 4  magenta
        { {  0.5f, -0.5f,  0.5f }, { 0, 1, 1, 1 } },  // 5  cyan
        { {  0.5f,  0.5f,  0.5f }, { 1, 1, 1, 1 } },  // 6  white
        { { -0.5f,  0.5f,  0.5f }, { 0.5f, 0.5f, 0.5f, 1 } }, // 7  gray
    };

    // 12 triangles (36 indices)
    UINT16 cubeIndices[] = {
        // Front
        0, 2, 1,  0, 3, 2,
        // Back
        4, 5, 6,  4, 6, 7,
        // Left
        4, 7, 3,  4, 3, 0,
        // Right
        1, 2, 6,  1, 6, 5,
        // Top
        3, 7, 6,  3, 6, 2,
        // Bottom
        4, 0, 1,  4, 1, 5,
    };

    auto CreateUploadBuffer = [&](ComPtr<ID3D12Resource>& buf, const void* data, UINT size) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width            = size;
        rd.Height           = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels        = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        ThrowIfFailed(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&buf)), "CreateUploadBuffer");

        void* mapped = nullptr;
        D3D12_RANGE readRange = { 0, 0 };
        ThrowIfFailed(buf->Map(0, &readRange, &mapped));
        memcpy(mapped, data, size);
        buf->Unmap(0, nullptr);
    };

    // Vertex buffer
    CreateUploadBuffer(g_vertexBuffer, cubeVerts, sizeof(cubeVerts));
    g_vertexBufferView.BufferLocation = g_vertexBuffer->GetGPUVirtualAddress();
    g_vertexBufferView.StrideInBytes  = sizeof(Vertex);
    g_vertexBufferView.SizeInBytes    = sizeof(cubeVerts);

    // Index buffer
    CreateUploadBuffer(g_indexBuffer, cubeIndices, sizeof(cubeIndices));
    g_indexBufferView.BufferLocation = g_indexBuffer->GetGPUVirtualAddress();
    g_indexBufferView.Format         = DXGI_FORMAT_R16_UINT;
    g_indexBufferView.SizeInBytes    = sizeof(cubeIndices);

    // Constant buffer (256-byte aligned)
    {
        const UINT cbSize = (sizeof(CBuffer) + 255) & ~255;
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width            = cbSize;
        rd.Height           = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels        = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        ThrowIfFailed(g_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&g_constantBuffer)), "CreateCB");

        D3D12_CONSTANT_BUFFER_VIEW_DESC cbvDesc = {};
        cbvDesc.BufferLocation = g_constantBuffer->GetGPUVirtualAddress();
        cbvDesc.SizeInBytes    = cbSize;
        g_device->CreateConstantBufferView(&cbvDesc, g_cbvHeap->GetCPUDescriptorHandleForHeapStart());

        D3D12_RANGE readRange = { 0, 0 };
        ThrowIfFailed(g_constantBuffer->Map(0, &readRange, (void**)&g_cbvDataBegin));
    }
}

// ---------- render --------------------------------------------------------
void Render()
{
    ThrowIfFailed(g_commandAllocator->Reset());
    ThrowIfFailed(g_commandList->Reset(g_commandAllocator.Get(), g_pipelineState.Get()));

    // Update MVP
    {
        float t = (float)g_framesRendered * 0.02f;
        Float4x4 world = MatMul(MatRotationX(t * 0.7f), MatRotationY(t));
        Float4x4 view  = MatLookAt(0, 1.0f, -2.5f, 0, 0, 0, 0, 1, 0);
        Float4x4 proj  = MatPerspective(3.14159f / 4.0f, (float)WindowWidth / (float)WindowHeight, 0.1f, 100.0f);
        Float4x4 mvp   = MatMul(MatMul(world, view), proj);
        memcpy(g_cbvDataBegin, &mvp, sizeof(mvp));
    }

    // Transition: present -> render target
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type  = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource   = g_renderTargets[g_frameIndex].Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    g_commandList->ResourceBarrier(1, &barrier);

    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtvHandle.ptr += g_frameIndex * g_rtvDescriptorSize;
    D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = g_dsvHeap->GetCPUDescriptorHandleForHeapStart();

    float clearColor[4] = { 0.15f, 0.15f, 0.25f, 1.0f };
    g_commandList->ClearRenderTargetView(rtvHandle, clearColor, 0, nullptr);
    g_commandList->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    g_commandList->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);

    // Set descriptor heap for CBV
    ID3D12DescriptorHeap* heaps[] = { g_cbvHeap.Get() };
    g_commandList->SetDescriptorHeaps(1, heaps);
    g_commandList->SetGraphicsRootSignature(g_rootSignature.Get());
    g_commandList->SetGraphicsRootDescriptorTable(0, g_cbvHeap->GetGPUDescriptorHandleForHeapStart());

    D3D12_VIEWPORT vp = { 0, 0, (float)WindowWidth, (float)WindowHeight, 0, 1 };
    D3D12_RECT scissor = { 0, 0, (LONG)WindowWidth, (LONG)WindowHeight };
    g_commandList->RSSetViewports(1, &vp);
    g_commandList->RSSetScissorRects(1, &scissor);
    g_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_commandList->IASetVertexBuffers(0, 1, &g_vertexBufferView);
    g_commandList->IASetIndexBuffer(&g_indexBufferView);
    g_commandList->DrawIndexedInstanced(36, 1, 0, 0, 0);

    // Transition: render target -> present
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_PRESENT;
    g_commandList->ResourceBarrier(1, &barrier);

    ThrowIfFailed(g_commandList->Close());

    ID3D12CommandList* lists[] = { g_commandList.Get() };
    g_commandQueue->ExecuteCommandLists(1, lists);
    ThrowIfFailed(g_swapChain->Present(1, 0));

    WaitForGpu();
    g_frameIndex = g_swapChain->GetCurrentBackBufferIndex();
}

void WaitForGpu()
{
    g_fenceValue++;
    g_commandQueue->Signal(g_fence.Get(), g_fenceValue);
    if (g_fence->GetCompletedValue() < g_fenceValue)
    {
        g_fence->SetEventOnCompletion(g_fenceValue, g_fenceEvent);
        WaitForSingleObject(g_fenceEvent, INFINITE);
    }
}

void Cleanup()
{
    if (g_cbvDataBegin) { g_constantBuffer->Unmap(0, nullptr); g_cbvDataBegin = nullptr; }
    CloseHandle(g_fenceEvent);
}
