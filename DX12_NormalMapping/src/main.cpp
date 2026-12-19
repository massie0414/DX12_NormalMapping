#include "NormalMappingApp.h"

#include <windowsx.h>

#include <exception>
#include <memory>
#include <string>

namespace
{
constexpr wchar_t kWindowClass[] = L"DX12NormalMappingWindow";
constexpr UINT    kInitialWidth  = 1280;
constexpr UINT    kInitialHeight = 720;

NormalMappingApp* g_app = nullptr;

void ShowError(const char* message)
{
    MessageBoxA(nullptr, message, "DX12 Normal Mapping - Error", MB_OK | MB_ICONERROR);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    try
    {
        switch (msg)
        {
        case WM_SIZE:
            if (g_app)
                g_app->OnResize(LOWORD(lParam), HIWORD(lParam));
            return 0;
        case WM_KEYDOWN:
            if (g_app)
                g_app->OnKeyDown(wParam);
            return 0;
        case WM_LBUTTONDOWN:
            if (g_app)
                g_app->OnMouseDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        case WM_LBUTTONUP:
            if (g_app)
                g_app->OnMouseUp();
            return 0;
        case WM_MOUSEMOVE:
            if (g_app)
                g_app->OnMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        case WM_MOUSEWHEEL:
            if (g_app)
                g_app->OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
    }
    catch (const std::exception& e)
    {
        ShowError(e.what());
        PostQuitMessage(1);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
} // namespace

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int nCmdShow)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    RECT rect{ 0, 0, static_cast<LONG>(kInitialWidth), static_cast<LONG>(kInitialHeight) };
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

    HWND hwnd = CreateWindowExW(0, kWindowClass, L"DX12 Normal Mapping", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, hInstance, nullptr);
    if (!hwnd)
    {
        ShowError("CreateWindowExW failed");
        return 1;
    }

    std::unique_ptr<NormalMappingApp> app;
    try
    {
        RECT client{};
        GetClientRect(hwnd, &client);
        app = std::make_unique<NormalMappingApp>(hwnd, client.right - client.left, client.bottom - client.top);
    }
    catch (const std::exception& e)
    {
        ShowError(e.what());
        DestroyWindow(hwnd);
        return 1;
    }
    g_app = app.get();

    ShowWindow(hwnd, nCmdShow);

    MSG msg{};
    while (msg.message != WM_QUIT)
    {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }

        try
        {
            app->Tick();
        }
        catch (const std::exception& e)
        {
            ShowError(e.what());
            g_app = nullptr;
            DestroyWindow(hwnd);
            return 1;
        }
    }

    g_app = nullptr;
    app.reset(); // GPU の完了を待ってから解放
    return static_cast<int>(msg.wParam);
}
