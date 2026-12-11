#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>
#include <utility>

using Pixel = std::uint32_t;
struct Picture {
    int width = 0, height = 0;
    std::vector<Pixel> pixels;
    std::vector<unsigned char> outside;
    std::vector<unsigned char> fillMask;
    Pixel displayFill = 0;
};

Picture picture;
POINT offset{}, pressed{}, original{};
bool held = false, dragged = false;
COLORREF palette[16]{};
constexpr UINT openCommand = 100;

bool OpenPicture(HWND window, const wchar_t* path) {
    auto bitmap = static_cast<HBITMAP>(LoadImageW(nullptr, path, IMAGE_BITMAP, 0, 0,
                                                  LR_LOADFROMFILE | LR_CREATEDIBSECTION));
    if (!bitmap) return false;

    BITMAP properties{};
    GetObjectW(bitmap, sizeof(properties), &properties);
    const int width = properties.bmWidth, height = properties.bmHeight;
    if (width <= 0 || height <= 0 || std::uint64_t(width) * height > 32'000'000) {
        DeleteObject(bitmap);
        return false;
    }

    BITMAPINFO info{};
    auto& header = info.bmiHeader;
    header.biSize = sizeof(header);
    header.biWidth = width;
    header.biHeight = -height;
    header.biPlanes = 1;
    header.biBitCount = 32;
    std::vector<Pixel> pixels(std::size_t(width) * height);
    HDC dc = GetDC(window);
    const int rows = GetDIBits(dc, bitmap, 0, height, pixels.data(), &info, DIB_RGB_COLORS);
    ReleaseDC(window, dc);
    DeleteObject(bitmap);
    if (rows != height) return false;
    for (auto& pixel : pixels) pixel &= 0xFFFFFF;

    const Pixel background = pixels.front();
    std::vector<unsigned char> outside(pixels.size());
    std::vector<int> queue;
    auto visit = [&](int x, int y) {
        const int index = y * width + x;
        if (!outside[index] && pixels[index] == background) {
            outside[index] = 1;
            queue.push_back(index);
        }
    };
    for (int x = 0; x < width; ++x) {
        visit(x, 0);
        visit(x, height - 1);
    }
    for (int y = 0; y < height; ++y) {
        visit(0, y);
        visit(width - 1, y);
    }
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const int x = queue[i] % width, y = queue[i] / width;
        if (x > 0) visit(x - 1, y);
        if (x + 1 < width) visit(x + 1, y);
        if (y > 0) visit(x, y - 1);
        if (y + 1 < height) visit(x, y + 1);
    }

    int left = width, top = height, right = -1, bottom = -1;
    std::unordered_map<Pixel, int> counts;
    Pixel fill = 0;
    int maxCount = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int index = y * width + x;
            if (outside[index]) continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
            const Pixel color = pixels[index];
            const int count = ++counts[color];
            if (count > maxCount) {
                fill = color;
                maxCount = count;
            }
        }
    }
    if (right < left) return false;

    Picture result;
    result.width = right - left + 1;
    result.height = bottom - top + 1;
    for (int y = top; y <= bottom; ++y) {
        const int start = y * width + left;
        result.pixels.insert(result.pixels.end(), pixels.begin() + start,
                             pixels.begin() + start + result.width);
        result.outside.insert(result.outside.end(), outside.begin() + start,
                              outside.begin() + start + result.width);
    }
    result.displayFill = fill;
    for (std::size_t i = 0; i < result.pixels.size(); ++i)
        result.fillMask.push_back(!result.outside[i] && result.pixels[i] == fill);
    picture = std::move(result);
    offset = {};
    InvalidateRect(window, nullptr, FALSE);
    return true;
}

constexpr int margin = 16;
struct Placement { int x, y, width, height; };
Placement Place(HWND window) {
    RECT area{};
    GetClientRect(window, &area);
    if (!picture.width || area.right <= 0 || area.bottom <= 0) return {};
    const int gapX = std::min(margin, static_cast<int>((area.right - 1) / 2));
    const int gapY = std::min(margin, static_cast<int>((area.bottom - 1) / 2));
    const double scale = std::min({1.0, double(area.right - 2 * gapX) / picture.width,
                                  double(area.bottom - 2 * gapY) / picture.height});
    const int w = std::max(1, int(picture.width * scale));
    const int h = std::max(1, int(picture.height * scale));
    return {int(std::clamp(area.right - gapX - w + offset.x, 0L, area.right - w)),
            int(std::clamp(gapY + offset.y, 0L, area.bottom - h)), w, h};
}

bool Hit(HWND window, POINT point) {
    const auto box = Place(window);
    const int x = point.x - box.x, y = point.y - box.y;
    if (x < 0 || y < 0 || x >= box.width || y >= box.height) return false;
    const auto sx = std::int64_t(x) * picture.width / box.width;
    const auto sy = std::int64_t(y) * picture.height / box.height;
    return !picture.outside[sy * picture.width + sx];
}

void Draw(HWND window, HDC dc) {
    RECT area{};
    GetClientRect(window, &area);
    const COLORREF canvas = GetSysColor(COLOR_WINDOW);
    FillRect(dc, &area, GetSysColorBrush(COLOR_WINDOW));
    const auto box = Place(window);
    if (!box.width) {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        DrawTextW(dc, L"Выберите Файл → Открыть BMP…", -1, &area,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }
    const Pixel base = (GetRValue(canvas) << 16) | (GetGValue(canvas) << 8) | GetBValue(canvas);
    auto display = picture.pixels;
    for (std::size_t i = 0; i < display.size(); ++i) {
        if (picture.outside[i]) display[i] = base;
        else if (picture.fillMask[i]) display[i] = picture.displayFill;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = picture.width;
    info.bmiHeader.biHeight = -picture.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, box.x, box.y, box.width, box.height, 0, 0,
                  picture.width, picture.height, display.data(), &info, DIB_RGB_COLORS, SRCCOPY);
}

void ChooseBitmapFile(HWND window) {
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window;
    dialog.lpstrFilter = L"Изображения BMP (*.bmp)\0*.bmp\0Все файлы\0*.*\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = ARRAYSIZE(path);
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog) && !OpenPicture(window, path))
        MessageBoxW(window, L"Не удалось загрузить BMP с фигурой.", L"Ошибка", MB_ICONERROR);
}

void Recolor(HWND window) {
    CHOOSECOLORW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window;
    dialog.lpCustColors = palette;
    dialog.rgbResult = RGB(picture.displayFill >> 16, picture.displayFill >> 8, picture.displayFill);
    dialog.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&dialog)) return;
    const Pixel color = (GetRValue(dialog.rgbResult) << 16) |
                        (GetGValue(dialog.rgbResult) << 8) | GetBValue(dialog.rgbResult);
    picture.displayFill = color;
    InvalidateRect(window, nullptr, FALSE);
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    switch (message) {
    case WM_COMMAND:
        if (LOWORD(wParam) == openCommand) ChooseBitmapFile(window);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        Draw(window, dc);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_PRINTCLIENT:
        Draw(window, reinterpret_cast<HDC>(wParam));
        return 0;
    case WM_SIZE:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        if (Hit(window, point)) {
            const auto box = Place(window);
            pressed = point;
            original = {box.x, box.y};
            held = true;
            dragged = false;
            SetCapture(window);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (held) {
            const LONG dx = point.x - pressed.x, dy = point.y - pressed.y;
            dragged = dragged || std::abs(dx) >= GetSystemMetrics(SM_CXDRAG) ||
                                 std::abs(dy) >= GetSystemMetrics(SM_CYDRAG);
            if (dragged) {
                RECT area{};
                GetClientRect(window, &area);
                const auto box = Place(window);
                const LONG anchorX = area.right - std::min(margin, int((area.right - 1) / 2)) - box.width;
                const LONG anchorY = std::min(margin, int((area.bottom - 1) / 2));
                offset = {std::clamp(original.x + dx, 0L, area.right - box.width) - anchorX,
                          std::clamp(original.y + dy, 0L, area.bottom - box.height) - anchorY};
                InvalidateRect(window, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (held) {
            held = false;
            ReleaseCapture();
            if (!dragged && Hit(window, point)) Recolor(window);
        }
        return 0;
    case WM_CAPTURECHANGED:
        held = false;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    WNDCLASSW type{};
    type.lpfnWndProc = WindowProc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = L"PR2BitmapWindow";
    if (!RegisterClassW(&type)) return 1;
    HMENU menu = CreateMenu(), file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, openCommand, L"&Открыть BMP…");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&Файл");
    HWND window = CreateWindowExW(0, type.lpszClassName, L"Практическая работа № 2 — просмотр BMP",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 740, 465, nullptr, menu, instance, nullptr);
    if (!window) {
        DestroyMenu(menu);
        return 1;
    }
    int argumentCount = 0;
    wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (arguments) {
        if (argumentCount == 2 && !OpenPicture(window, arguments[1]))
            MessageBoxW(window, L"Не удалось загрузить BMP с фигурой.", L"Ошибка", MB_ICONERROR);
        LocalFree(arguments);
    }
    ShowWindow(window, show);
    MSG message{};
    BOOL result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return result < 0 ? 1 : static_cast<int>(message.wParam);
}



