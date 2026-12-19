// main.cpp
//
// エントリポイント: コマンドライン引数の解析、ウィンドウの作成、メッセージループ。

#include "App.h"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <exception>
#include <string>

namespace
{
constexpr wchar_t kWindowClassName[] = L"DX12GpuParticlesWindow";
constexpr wchar_t kWindowTitle[]     = L"DX12 GPU Particles";

constexpr wchar_t kUsage[] =
    L"DX12_GPU_Particles.exe [オプション]\n"
    L"\n"
    L"  --warp                  WARP (ソフトウェアラスタライザ) で実行する\n"
    L"  --novsync               垂直同期を無効にする\n"
    L"  --debug                 D3D12 デバッグレイヤーを有効にする (Debug ビルドでは常に有効)\n"
    L"  --gbv                   GPU ベースの検証も有効にする (とても遅い)\n"
    L"  --width N --height N    ウィンドウのクライアント領域のサイズ\n"
    L"  --max-particles N       パーティクルの最大数 (既定 1048576)\n"
    L"  --frames N              N フレーム描画したら終了する\n"
    L"  --screenshot FILE.png   最後のフレームを PNG で保存する (--frames と併用)\n"
    L"  --log FILE.txt          ログをファイルにも書き出す\n";

constexpr uint32_t kMinParticles = 1024;
constexpr uint32_t kMaxParticles = 65535u * PARTICLE_GROUP_SIZE;   // Dispatch のスレッドグループ数の上限から

App*               g_app          = nullptr;
bool               g_fullscreen   = false;
RECT               g_windowedRect = {};
std::exception_ptr g_pendingException;   // ウィンドウプロシージャ内で起きた例外 (メッセージループで再送出する)

bool ParseUInt(const wchar_t* text, uint32_t& value)
{
    wchar_t*                 end    = nullptr;
    const unsigned long long parsed = wcstoull(text, &end, 10);
    if (end == text || *end != L'\0' || parsed > 0xFFFFFFFFull)
    {
        return false;
    }
    value = static_cast<uint32_t>(parsed);
    return true;
}

// false を返したら終了する (error が空なら --help)
bool ParseCommandLine(AppOptions& options, std::wstring& error)
{
    int     argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr)
    {
        return true;
    }

    bool ok = true;
    for (int i = 1; i < argc && ok; ++i)
    {
        const std::wstring arg = argv[i];

        auto nextText = [&](std::wstring& out) -> bool {
            if (i + 1 >= argc)
            {
                error = arg + L" には値が必要です";
                return false;
            }
            out = argv[++i];
            return true;
        };
        auto nextUInt = [&](uint32_t& out) -> bool {
            std::wstring text;
            if (!nextText(text))
            {
                return false;
            }
            if (!ParseUInt(text.c_str(), out))
            {
                error = arg + L" の値が不正です: " + text;
                return false;
            }
            return true;
        };

        uint32_t value = 0;
        if (arg == L"--warp")
        {
            options.useWarp = true;
        }
        else if (arg == L"--novsync")
        {
            options.vsync = false;
        }
        else if (arg == L"--debug")
        {
            options.debugLayer = true;
        }
        else if (arg == L"--gbv")
        {
            options.gpuValidation = true;
        }
        else if (arg == L"--width")
        {
            ok            = nextUInt(value);
            options.width = value;
        }
        else if (arg == L"--height")
        {
            ok             = nextUInt(value);
            options.height = value;
        }
        else if (arg == L"--max-particles")
        {
            ok                   = nextUInt(value);
            options.maxParticles = std::clamp(value, kMinParticles, kMaxParticles);
        }
        else if (arg == L"--frames")
        {
            ok                      = nextUInt(value);
            options.exitAfterFrames = value;
        }
        else if (arg == L"--screenshot")
        {
            ok = nextText(options.screenshotPath);
        }
        else if (arg == L"--log")
        {
            ok = nextText(options.logPath);
        }
        else if (arg == L"--help" || arg == L"-h" || arg == L"/?")
        {
            error.clear();
            ok = false;
        }
        else
        {
            error = L"不明なオプションです: " + arg;
            ok    = false;
        }
    }
    LocalFree(argv);
    return ok;
}

// ボーダーレスウィンドウでのフルスクリーン切り替え (F11 / Alt+Enter)
void ToggleFullscreen(HWND hwnd)
{
    if (!g_fullscreen)
    {
        GetWindowRect(hwnd, &g_windowedRect);
        MONITORINFO monitor = { sizeof(monitor) };
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
        SetWindowLongPtrW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(hwnd, HWND_TOP, monitor.rcMonitor.left, monitor.rcMonitor.top,
                     monitor.rcMonitor.right - monitor.rcMonitor.left, monitor.rcMonitor.bottom - monitor.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    }
    else
    {
        SetWindowLongPtrW(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(hwnd, nullptr, g_windowedRect.left, g_windowedRect.top,
                     g_windowedRect.right - g_windowedRect.left, g_windowedRect.bottom - g_windowedRect.top,
                     SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOOWNERZORDER);
    }
    g_fullscreen = !g_fullscreen;
}

LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_SIZE:
        if (g_app != nullptr)
        {
            g_app->OnResize(LOWORD(lParam), HIWORD(lParam));
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE)
        {
            DestroyWindow(hwnd);
        }
        else if (wParam == VK_F11)
        {
            ToggleFullscreen(hwnd);
        }
        else if (g_app != nullptr)
        {
            g_app->OnKeyDown(wParam);
        }
        return 0;

    case WM_SYSKEYDOWN:
        if (wParam == VK_RETURN && (lParam & (1 << 29)) != 0)   // Alt+Enter
        {
            ToggleFullscreen(hwnd);
            return 0;
        }
        break;

    case WM_LBUTTONDOWN:
        SetCapture(hwnd);
        if (g_app != nullptr)
        {
            g_app->OnMouseButton(0, true, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;

    case WM_LBUTTONUP:
        ReleaseCapture();
        if (g_app != nullptr)
        {
            g_app->OnMouseButton(0, false, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;

    case WM_RBUTTONDOWN:
        if (g_app != nullptr)
        {
            g_app->OnMouseButton(1, true, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;

    case WM_MOUSEMOVE:
        if (g_app != nullptr)
        {
            g_app->OnMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (g_app != nullptr)
        {
            g_app->OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
        }
        return 0;

    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = { 320, 240 };
        return 0;

    case WM_DPICHANGED:
    {
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    // 例外をウィンドウプロシージャ (OS のコールバック) の外へ投げないよう、いったん保存する
    try
    {
        return HandleMessage(hwnd, message, wParam, lParam);
    }
    catch (...)
    {
        if (!g_pendingException)
        {
            g_pendingException = std::current_exception();
        }
        return 0;
    }
}

void RethrowPendingException()
{
    if (g_pendingException)
    {
        std::exception_ptr exception = g_pendingException;
        g_pendingException           = nullptr;
        std::rethrow_exception(exception);
    }
}

HWND CreateMainWindow(HINSTANCE instance, const AppOptions& options)
{
    WNDCLASSEXW windowClass   = { sizeof(windowClass) };
    windowClass.style         = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc   = WndProc;
    windowClass.hInstance     = instance;
    windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon         = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.lpszClassName = kWindowClassName;
    if (RegisterClassExW(&windowClass) == 0)
    {
        THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
    }

    // 既定のサイズは 1280x720 を DPI に合わせて拡大し、作業領域に収まるよう縮める
    const UINT dpi          = GetDpiForSystem();
    LONG       clientWidth  = static_cast<LONG>(options.width);
    LONG       clientHeight = static_cast<LONG>(options.height);
    if (clientWidth <= 0 || clientHeight <= 0)
    {
        clientWidth  = MulDiv(1280, static_cast<int>(dpi), 96);
        clientHeight = MulDiv(720, static_cast<int>(dpi), 96);

        RECT workArea = {};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        const double maxWidth  = (workArea.right - workArea.left) * 0.9;
        const double maxHeight = (workArea.bottom - workArea.top) * 0.9;
        const double scale     = std::min({ 1.0, maxWidth / clientWidth, maxHeight / clientHeight });
        clientWidth            = static_cast<LONG>(clientWidth * scale);
        clientHeight           = static_cast<LONG>(clientHeight * scale);
    }

    RECT rect = { 0, 0, clientWidth, clientHeight };
    AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);

    HWND hwnd = CreateWindowExW(0, kWindowClassName, kWindowTitle, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
    if (hwnd == nullptr)
    {
        THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
    }
    return hwnd;
}
} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int showCommand)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    AppOptions   options;
    std::wstring error;
    if (!ParseCommandLine(options, error))
    {
        const std::wstring message = error.empty() ? std::wstring(kUsage) : error + L"\n\n" + kUsage;
        MessageBoxW(nullptr, message.c_str(), kWindowTitle, error.empty() ? MB_ICONINFORMATION : MB_ICONERROR);
        return error.empty() ? 0 : 1;
    }

    if (!options.logPath.empty())
    {
        LogOpenFile(options.logPath);
    }

    // スクリーンショットの PNG 保存 (WIC) に COM を使う
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    int  exitCode = 0;
    HWND hwnd     = nullptr;
    try
    {
        hwnd = CreateMainWindow(instance, options);

        App app(options);
        app.Initialize(hwnd);
        g_app = &app;
        ShowWindow(hwnd, showCommand);

        bool running = true;
        while (running)
        {
            MSG message = {};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == WM_QUIT)
                {
                    running = false;
                    break;
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            RethrowPendingException();

            if (running && !app.Frame())
            {
                running = false;   // --frames で指定したフレーム数に達した
            }
        }

        app.Shutdown();
        exitCode = app.ExitCode();
        g_app    = nullptr;
    }
    catch (const std::exception& e)
    {
        g_app = nullptr;
        LogPrint("Fatal error: %s", e.what());
        if (options.exitAfterFrames == 0)   // 自動実行 (--frames) のときはダイアログで止めない
        {
            MessageBoxW(hwnd, Utf8ToWide(e.what()).c_str(), L"DX12 GPU Particles - エラー", MB_ICONERROR | MB_OK);
        }
        exitCode = 1;
    }

    if (hwnd != nullptr && IsWindow(hwnd))
    {
        DestroyWindow(hwnd);
    }
    LogCloseFile();
    if (SUCCEEDED(coInit))
    {
        CoUninitialize();
    }
    return exitCode;
}
