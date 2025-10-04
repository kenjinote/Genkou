// main.cpp
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <imm.h>
#include <wrl.h>
#include <string>
#include <vector>
#include <memory>
#include <cassert>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "imm32.lib")

using Microsoft::WRL::ComPtr;

static const wchar_t CLASS_NAME[] = L"GenkouYoushiWindowClass";

// cell size (px)
static const float CELL_W = 40.0f;
static const float CELL_H = 40.0f;

struct App
{
    HWND hwnd = nullptr;

    // Direct2D / DirectWrite
    ComPtr<ID2D1Factory> d2dFactory;
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brushGrid;
    ComPtr<ID2D1SolidColorBrush> brushText;
    ComPtr<ID2D1SolidColorBrush> brushComposition;
    ComPtr<IDWriteFactory> dwFactory;
    ComPtr<IDWriteTextFormat> textFormat;

    // cached grid (offscreen)
    ComPtr<ID2D1BitmapRenderTarget> gridCache;
    bool gridCacheValid = false;

    // logical grid size
    int rows = 0;
    int cols = 0;

    // text storage: rows x cols, L'\0' is empty
    std::vector<wchar_t> cells;

    // caret pos
    int caretRow = 0;
    int caretCol = 0;

    // IME composition (temporary)
    std::wstring composition; // shown but not committed

    // font size derived from CELL_H
    float fontSize = 20.0f;

    // create factories and resources
    HRESULT InitializeD2D()
    {
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory),
            nullptr,
            reinterpret_cast<void**>(d2dFactory.GetAddressOf())
        );
        if (FAILED(hr)) return hr;
        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwFactory.GetAddressOf()));
        if (FAILED(hr)) return hr;

        // Text format
        hr = dwFactory->CreateTextFormat(
            L"Yu Gothic UI", // if not present, fallback occurs
            nullptr,
            DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            fontSize,
            L"en-US",
            &textFormat);
        if (FAILED(hr)) return hr;

        textFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

        return S_OK;
    }

    void CreateDeviceResources()
    {
        if (rt) return;
        RECT rc;
        GetClientRect(hwnd, &rc);
        D2D1_SIZE_U size = D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top);

        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            0, 0);

        D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(hwnd, size);

        HRESULT hr = d2dFactory->CreateHwndRenderTarget(props, hwndProps, &rt);
        if (FAILED(hr)) {
            rt.Reset();
            return;
        }

        rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &brushGrid);
        rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &brushText);
        rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Blue), &brushComposition);

        // mark cache invalid so grid is (re)created
        gridCacheValid = false;
    }

    void DiscardDeviceResources()
    {
        gridCache.Reset();
        brushGrid.Reset();
        brushText.Reset();
        brushComposition.Reset();
        rt.Reset();
    }

    // compute rows/cols based on client size
    void RecalculateGrid()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;

        cols = max(1, static_cast<int>(w / CELL_W));
        rows = max(1, static_cast<int>(h / CELL_H));

        cells.assign(rows * cols, L'\0');

        // clamp caret
        caretRow = min(caretRow, rows - 1);
        caretCol = min(caretCol, cols - 1);

        gridCacheValid = false;
    }

    // draw grid into gridCache bitmap target (cached)
// メンバ変数として保持している前提
// Microsoft::WRL::ComPtr<ID2D1Bitmap> gridBitmap;
// Microsoft::WRL::ComPtr<ID2D1BitmapRenderTarget> gridCache;
// Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> gridBrush;
// ID2D1HwndRenderTarget* renderTarget; (外部で生成済み)

    void EnsureGridCache()
    {
        if (gridCacheValid) return; // 既に作成済みなら何もしない
        if (!rt) return;

        D2D1_SIZE_F size = rt->GetSize();

        // グリッドキャッシュ用レンダリングターゲットを作成
        gridCache.Reset();
        HRESULT hr = rt->CreateCompatibleRenderTarget(
            D2D1::SizeF(size.width, size.height),
            &gridCache
        );
        if (FAILED(hr)) return;

        // グリッド描画
        gridCache->BeginDraw();
        gridCache->Clear(D2D1::ColorF(D2D1::ColorF::White));

        const float cellWidth = CELL_W;
        const float cellHeight = CELL_H;

        ComPtr<ID2D1SolidColorBrush> brush;
        gridCache->CreateSolidColorBrush(
            D2D1::ColorF(D2D1::ColorF::LightGray),
            &brush
        );

        // 縦線
        for (float x = 0; x < size.width; x += cellWidth) {
            gridCache->DrawLine(
                D2D1::Point2F(x, 0),
                D2D1::Point2F(x, size.height),
                brush.Get()
            );
        }

        // 横線
        for (float y = 0; y < size.height; y += cellHeight) {
            gridCache->DrawLine(
                D2D1::Point2F(0, y),
                D2D1::Point2F(size.width, y),
                brush.Get()
            );
        }

        hr = gridCache->EndDraw();
        if (SUCCEEDED(hr)) {
            gridCacheValid = true;
        }
    }

    // draw everything
    void OnPaint()
    {
        CreateDeviceResources();
        if (!rt) return;

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(D2D1::ColorF::White));

        EnsureGridCache();

        // draw grid cache (as bitmap)
        if (gridCache) {
            ComPtr<ID2D1Bitmap> bmp;
            gridCache->GetBitmap(&bmp);
            if (bmp) {
                rt->DrawBitmap(bmp.Get());
            }
        }
        else {
            // fallback: draw grid directly
            for (int c = 0; c <= cols; ++c) {
                float x = c * CELL_W;
                rt->DrawLine(D2D1::Point2F(x, 0), D2D1::Point2F(x, rows * CELL_H), brushGrid.Get(), 1.0f);
            }
            for (int r = 0; r <= rows; ++r) {
                float y = r * CELL_H;
                rt->DrawLine(D2D1::Point2F(0, y), D2D1::Point2F(cols * CELL_W, y), brushGrid.Get(), 1.0f);
            }
        }

        // draw stored characters
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                wchar_t ch = cells[r * cols + c];
                if (ch == L'\0') continue;

                std::wstring s(1, ch);
                D2D1_RECT_F layoutRect = D2D1::RectF(c * CELL_W + 4, r * CELL_H + 2, (c + 1) * CELL_W - 4, (r + 1) * CELL_H - 2);
                rt->DrawTextW(s.c_str(), static_cast<UINT32>(s.size()), textFormat.Get(), layoutRect, brushText.Get());
            }
        }

        // draw composition string (IME) at caret if present
        if (!composition.empty()) {
            D2D1_RECT_F layoutRect = D2D1::RectF(caretCol * CELL_W + 4, caretRow * CELL_H + 2, (caretCol + 1) * CELL_W - 4, (caretRow + 1) * CELL_H - 2);
            rt->DrawTextW(composition.c_str(), static_cast<UINT32>(composition.size()), textFormat.Get(), layoutRect, brushComposition.Get());
        }

        // draw caret rectangle (simple)
        D2D1_RECT_F caretRect = D2D1::RectF(caretCol * CELL_W + 1, caretRow * CELL_H + 1, (caretCol + 1) * CELL_W - 1, (caretRow + 1) * CELL_H - 1);
        rt->DrawRectangle(caretRect, brushText.Get(), 1.0f);

        HRESULT hr = rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            DiscardDeviceResources();
        }
    }

    // commit a wchar (non-control) into current caret
    void CommitChar(wchar_t ch)
    {
        cells[caretRow * cols + caretCol] = ch;
        // move caret right (wrap to next line)
        caretCol++;
        if (caretCol >= cols) {
            caretCol = 0;
            caretRow++;
            if (caretRow >= rows) caretRow = rows - 1;
        }
        composition.clear();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    // handle backspace
    void DoBackspace()
    {
        if (!composition.empty()) {
            // clear composition
            composition.clear();
        }
        else {
            if (caretCol == 0 && caretRow == 0) return;
            if (caretCol == 0) {
                caretRow--;
                caretCol = cols - 1;
            }
            else {
                caretCol--;
            }
            cells[caretRow * cols + caretCol] = L'\0';
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    // handle arrow movement
    void MoveCaretLeft() { if (caretCol > 0) caretCol--; else if (caretRow > 0) { caretRow--; caretCol = cols - 1; } InvalidateRect(hwnd, nullptr, FALSE); }
    void MoveCaretRight() { caretCol++; if (caretCol >= cols) { caretCol = 0; caretRow = min(rows - 1, caretRow + 1); } InvalidateRect(hwnd, nullptr, FALSE); }
    void MoveCaretUp() { if (caretRow > 0) caretRow--; InvalidateRect(hwnd, nullptr, FALSE); }
    void MoveCaretDown() { if (caretRow < rows - 1) caretRow++; InvalidateRect(hwnd, nullptr, FALSE); }

    // IME: get composition / result strings
    void OnIMEComposition(LPARAM lParam)
    {
        HIMC himc = ImmGetContext(hwnd);
        if (!himc) return;

        // result string (finalized)
        if (lParam & GCS_RESULTSTR) {
            LONG size = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0);
            if (size > 0) {
                std::wstring result;
                result.resize(size / sizeof(wchar_t));
                ImmGetCompositionStringW(himc, GCS_RESULTSTR, &result[0], size);
                // commit each wide char (may be multiple)
                for (wchar_t ch : result) {
                    if (ch == L'\r' || ch == L'\n') continue;
                    CommitChar(ch);
                }
            }
        }

        // composition string (ongoing)
        composition.clear();
        if (lParam & GCS_COMPSTR) {
            LONG size = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0);
            if (size > 0) {
                composition.resize(size / sizeof(wchar_t));
                ImmGetCompositionStringW(himc, GCS_COMPSTR, &composition[0], size);
            }
        }

        ImmReleaseContext(hwnd, himc);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

} g_app;

// Window proc
LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
    {
        g_app.hwnd = hWnd;
        if (FAILED(g_app.InitializeD2D())) {
            MessageBox(hWnd, L"Failed to init Direct2D/Write", L"Error", MB_OK);
            PostQuitMessage(1);
        }
        g_app.RecalculateGrid();
        return 0;
    }
    case WM_SIZE:
    {
        if (g_app.rt) {
            RECT rc;
            GetClientRect(hWnd, &rc);
            D2D1_SIZE_U size = D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top);
            g_app.rt->Resize(size);
            g_app.gridCacheValid = false;
        }
        g_app.RecalculateGrid();
        InvalidateRect(hWnd, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        BeginPaint(hWnd, &ps);
        g_app.OnPaint();
        EndPaint(hWnd, &ps);
        return 0;
    }
    case WM_CHAR:
    {
        wchar_t ch = static_cast<wchar_t>(wParam);
        if (ch == 8) { // backspace
            g_app.DoBackspace();
        }
        else if (ch == L'\r') {
            // move to next line start
            g_app.caretCol = 0;
            g_app.caretRow = min(g_app.rows - 1, g_app.caretRow + 1);
            InvalidateRect(hWnd, nullptr, FALSE);
        }
        else if (ch >= 32) {
            // printable; note: IME finalized characters also come here sometimes
            g_app.CommitChar(ch);
        }
        return 0;
    }
    case WM_KEYDOWN:
    {
        switch (wParam) {
        case VK_LEFT: g_app.MoveCaretLeft(); break;
        case VK_RIGHT: g_app.MoveCaretRight(); break;
        case VK_UP: g_app.MoveCaretUp(); break;
        case VK_DOWN: g_app.MoveCaretDown(); break;
        case VK_DELETE:
        {
            // delete at caret
            g_app.cells[g_app.caretRow * g_app.cols + g_app.caretCol] = L'\0';
            InvalidateRect(hWnd, nullptr, FALSE);
            break;
        }
        case VK_TAB:
        {
            // insert space(s)
            g_app.CommitChar(L' ');
            break;
        }
        }
        return 0;
    }
    case WM_IME_COMPOSITION:
    {
        g_app.OnIMEComposition(lParam);
        return 0;
    }
    case WM_DESTROY:
    {
        PostQuitMessage(0);
        return 0;
    }
    case WM_DISPLAYCHANGE:
    {
        InvalidateRect(hWnd, nullptr, FALSE);
        return 0;
    }
    default:
        return DefWindowProc(hWnd, msg, wParam, lParam);
    }
}

// WinMain
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow)
{
    WNDCLASS wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = CLASS_NAME;
    wc.hCursor = LoadCursor(nullptr, IDC_IBEAM);
    wc.hbrBackground = nullptr;

    RegisterClass(&wc);

    HWND hwnd = CreateWindowEx(
        0,
        CLASS_NAME,
        L"原稿用紙アプリ (Win32 + Direct2D + DirectWrite)",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1024, 768,
        nullptr, nullptr, hInstance, nullptr);

    if (!hwnd) return 0;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // enable default IME window
    ImmAssociateContext(hwnd, ImmGetContext(hwnd));

    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    return 0;
}
