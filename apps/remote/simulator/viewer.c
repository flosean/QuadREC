#include <windows.h>
#include <windowsx.h>
#include <stdio.h>
#include <stdint.h>
#include <wchar.h>
#include "simulation.h"
#include "remote_display.h"
#include "lvgl.h"

enum { SIDE = 480, LEFT = 20, TOP = 86, WIDTH = 520, HEIGHT = 704 };
static uint16_t draw_buffer[SIDE * 20];
static uint32_t pixels[SIDE * SIDE];
static HWND window;
static HFONT title, body, bold;
static bool touching, pressing;
static DWORD start;
static BITMAPINFO info;

/* The headless test captures the same framebuffer the window presents.
 * Write only in the test working directory, never during normal use. */
static bool screenshot(const char *name, int w, int h, const void *data)
{
    BITMAPINFOHEADER image = info.bmiHeader;
    image.biWidth = w;
    image.biHeight = -h;
    DWORD size = (DWORD)(w*h*4);
    BITMAPFILEHEADER header = {0};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + size;
    FILE *file = fopen(name, "wb");
    if (!file) return false;
    bool ok = fwrite(&header, sizeof(header), 1, file) &&
              fwrite(&image, sizeof(image), 1, file) && fwrite(data, size, 1, file);
    return fclose(file) == 0 && ok;
}

bool sim_capture(const char *name)
{
    lv_refr_now(NULL);
    return screenshot(name, SIDE, SIDE, pixels);
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *data)
{
    const uint16_t *src = (const uint16_t *)data;
    for (int y = area->y1; y <= area->y2; ++y) {
        for (int x = area->x1; x <= area->x2; ++x) {
            uint32_t c = *src++;
            pixels[y * SIDE + x] = ((c & 0xf800) << 8) | ((c & 0x7e0) << 5) | ((c & 0x1f) << 3);
        }
    }
    bool last = lv_display_flush_is_last(display);
    lv_display_flush_ready(display);
    if (window && last) InvalidateRect(window, NULL, FALSE);
}

static remote_font_t resource(int id)
{
    HRSRC res = FindResourceW(NULL, MAKEINTRESOURCEW(id), RT_RCDATA);
    return (remote_font_t){LockResource(LoadResource(NULL, res)), SizeofResource(NULL, res)};
}

static void panel(HDC dc, int x, int y, int w, int h, int r, COLORREF bg, HFONT font, LPCWSTR str)
{
    HBRUSH fill = CreateSolidBrush(bg);
    HGDIOBJ old = SelectObject(dc, fill);
    RoundRect(dc, x, y, x + w, y + h, r, r);
    SelectObject(dc, old);
    DeleteObject(fill);
    if (str) {
        RECT rect = {x, y, x + w, y + h};
        SelectObject(dc, font);
        DrawTextW(dc, str, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

static void paint(HDC dc)
{
    HDC d = CreateCompatibleDC(dc);
    HBITMAP b = CreateCompatibleBitmap(dc, WIDTH, HEIGHT);
    HGDIOBJ prev = SelectObject(d, b);
    SelectObject(d, GetStockObject(NULL_PEN));
    SetBkMode(d, TRANSPARENT);
    COLORREF backdrop = RGB(19,22,26);
    panel(d, 0, 0, WIDTH + 1, HEIGHT + 1, 0, backdrop, NULL, NULL);
    SetTextColor(d, RGB(236,239,242));
    panel(d, 12, 17, 210, 50, 1, backdrop, title, L"QuadREC   /   模擬");
    panel(d, 228, 18, 92, 48, 22, RGB(48,53,60), body, sim_scene()->asleep ? L"喚醒 S" : L"熄屏 S");
    panel(d, 332, 18, 165, 48, 22, pressing ? RGB(156,32,22) : RGB(223,49,38), bold, L"REC   空白鍵");
    panel(d, LEFT - 5, TOP - 5, SIDE + 10, SIDE + 10, 112, RGB(60,64,69), NULL, NULL);
    HRGN clip = CreateRoundRectRgn(LEFT, TOP, LEFT + SIDE + 1, TOP + SIDE + 1, 105, 105);
    SelectClipRgn(d, clip);
    if (sim_scene()->asleep) PatBlt(d, LEFT, TOP, SIDE, SIDE, BLACKNESS);
    else {
        /* Relative brightness preview only. Never change monitor settings. */
        static uint32_t dimmed[SIDE * SIDE];
        uint32_t level = sim_scene()->brightness;
        const void *source = pixels;
        if (level && level != 70) {
            unsigned scale = level == 100 ? 116 : level == 40 ? 72 : 46;
            for (unsigned i = 0; i < SIDE*SIDE; ++i) {
                uint32_t rgb = 0;
                for (unsigned shift = 0; shift < 24; shift += 8) {
                    unsigned value = ((pixels[i] >> shift) & 255) * scale / 100;
                    rgb |= (value > 255 ? 255 : value) << shift;
                }
                dimmed[i] = rgb;
            }
            source = dimmed;
        }
        SetDIBitsToDevice(d, LEFT, TOP, SIDE, SIDE, 0, 0, 0, SIDE, source, &info, DIB_RGB_COLORS);
    }
    SelectClipRgn(d, NULL);
    DeleteObject(clip);
    for (int i = 0; i < 6; ++i) {
        const wchar_t *names[] = {L"機身快門  C", L"模擬斷線  D", L"儲存滿  F",
                                  L"拍照／影片  P", L"空白名單  N", L"模擬重啟  R"};
        panel(d, 20 + 163 * (i%3), 580 + 46 * (i/3), 154, 39, 18, RGB(40,45,51), body, names[i]);
    }
    SetTextColor(d, RGB(164,175,187));
    panel(d, 0, 668, WIDTH, 33, 1, backdrop, body, L"相機資料為模擬，關閉視窗後不保留設定");
    BitBlt(dc, 0, 0, WIDTH, HEIGHT, d, 0, 0, SRCCOPY);
    SelectObject(d, prev);
    DeleteObject(b);
    DeleteDC(d);
}

bool sim_preview(const char *name)
{
    lv_refr_now(NULL);
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO layout = info;
    layout.bmiHeader.biWidth = WIDTH;
    layout.bmiHeader.biHeight = -HEIGHT;
    void *data = NULL;
    HBITMAP canvas = CreateDIBSection(dc, &layout, DIB_RGB_COLORS, &data, NULL, 0);
    if (!canvas) { DeleteDC(dc); return false; }
    HGDIOBJ old = SelectObject(dc, canvas);
    paint(dc);
    GdiFlush();
    bool ok = screenshot(name, WIDTH, HEIGHT, data);
    SelectObject(dc, old);
    DeleteObject(canvas);
    DeleteDC(dc);
    return ok;
}

static void release_key(void)
{
    pressing = false;
    sim_key(false);
    InvalidateRect(window, NULL, FALSE);
}

static LRESULT CALLBACK handler(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
    switch (msg) {
    case WM_LBUTTONDOWN:
        SetCapture(h);
        if (x >= LEFT && x < LEFT + SIDE && y >= TOP && y < TOP + SIDE) {
            touching = true;
            sim_pointer(true, x - LEFT, y - TOP);
        } else if (y >= 18 && y < 66 && x >= 332 && x < 497) {
            pressing = true;
            sim_key(true);
        } else if (y >= 18 && y < 66 && x >= 228 && x < 320) sim_event('S');
        else if (x >= 20 && x < 500 && (x - 20) % 163 < 154 &&
                 y >= 580 && y < 665 && (y - 580) % 46 < 39)
            sim_event("CDFPNR"[(x - 20) / 163 + 3 * ((y - 580) / 46)]);
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_MOUSEMOVE:
        if (touching) sim_pointer(true, x - LEFT, y - TOP);
        return 0;
    case WM_LBUTTONUP:
        if (touching) sim_pointer(false, x - LEFT, y - TOP);
        touching = false;
        release_key();
        ReleaseCapture();
        return 0;
    case WM_KILLFOCUS: case WM_CAPTURECHANGED:
        if (touching) sim_pointer(false, -100, -100);
        touching = false;
        if (pressing) release_key();
        return 0;
    case WM_KEYDOWN:
        if (l & (1L << 30)) return 0;
        if (w == VK_SPACE) { pressing = true; sim_key(true); }
        else sim_event((int)w);
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_KEYUP:
        if (w == VK_SPACE) release_key();
        return 0;
    case WM_TIMER: {
        bool asleep = sim_scene()->asleep;
        sim_tick(GetTickCount() - start);
        if (asleep != sim_scene()->asleep) InvalidateRect(h, NULL, FALSE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paint(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: return DefWindowProcW(h, msg, w, l);
    }
}

static HFONT make_font(int height, int weight)
{
    return CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft JhengHei UI");
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR args, int show)
{
    (void)previous;
    SetProcessDPIAware();
    lv_init();
    lv_display_t *display = lv_display_create(SIDE, SIDE);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    if (!remote_display_init(resource(101), resource(102), resource(103))) return 2;
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = SIDE;
    info.bmiHeader.biHeight = -SIDE;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    title = make_font(21, FW_BOLD);
    body = make_font(17, FW_MEDIUM);
    bold = make_font(19, FW_BOLD);
    if (!wcscmp(args, L"--check")) return sim_check();
    WNDCLASSW wc = {.lpfnWndProc = handler, .hInstance = instance, .hCursor = LoadCursorW(NULL, IDC_ARROW),
                    .lpszClassName = L"QuadRECRemoteSim"};
    if (!RegisterClassW(&wc)) return 3;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rect = {0, 0, WIDTH, HEIGHT};
    AdjustWindowRect(&rect, style, FALSE);
    start = GetTickCount();
    sim_init();
    window = CreateWindowW(wc.lpszClassName, L"QuadREC Remote   /   480 × 480", style, CW_USEDEFAULT, CW_USEDEFAULT,
                           rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, instance, NULL);
    if (!window) return 4;
    ShowWindow(window, show);
    SetTimer(window, 1, 10, NULL);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DeleteObject(title);
    DeleteObject(body);
    DeleteObject(bold);
    return 0;
}
