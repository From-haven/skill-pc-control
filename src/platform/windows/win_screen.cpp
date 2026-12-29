#include "platform/windows/win_screen.h"
#include <windows.h>

namespace pc::win_os {

std::optional<RawImage> WinScreenCapture::captureFull(std::string& error_out) {
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) {
        error_out = "Invalid virtual screen dimensions.";
        return std::nullopt;
    }

    HDC hscreen = GetDC(nullptr);
    if (!hscreen) {
        error_out = "GetDC(nullptr) failed.";
        return std::nullopt;
    }
    HDC hdc = CreateCompatibleDC(hscreen);
    HBITMAP hbm = CreateCompatibleBitmap(hscreen, vw, vh);
    HGDIOBJ old = SelectObject(hdc, hbm);

    BOOL ok = BitBlt(hdc, 0, 0, vw, vh, hscreen, vx, vy, SRCCOPY | CAPTUREBLT);

    BITMAPINFOHEADER bi{};
    bi.biSize        = sizeof(BITMAPINFOHEADER);
    bi.biWidth       = vw;
    bi.biHeight      = -vh; // top-down DIB
    bi.biPlanes      = 1;
    bi.biBitCount    = 32;
    bi.biCompression = BI_RGB;

    std::vector<uint8_t> bgra(static_cast<size_t>(vw) * vh * 4);
    if (ok) {
        GetDIBits(hdc, hbm, 0, static_cast<UINT>(vh), bgra.data(),
                  reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS);
    }

    SelectObject(hdc, old);
    DeleteObject(hbm);
    DeleteDC(hdc);
    ReleaseDC(nullptr, hscreen);

    if (!ok) {
        error_out = "BitBlt screenshot failed (desktop locked or UAC prompt?).";
        return std::nullopt;
    }

    RawImage img;
    img.width    = vw;
    img.height   = vh;
    img.channels = 3;
    img.pixels.resize(static_cast<size_t>(vw) * vh * 3);
    for (size_t i = 0, n = static_cast<size_t>(vw) * vh; i < n; ++i) {
        img.pixels[i * 3 + 0] = bgra[i * 4 + 2]; // R
        img.pixels[i * 3 + 1] = bgra[i * 4 + 1]; // G
        img.pixels[i * 3 + 2] = bgra[i * 4 + 0]; // B
    }
    return img;
}

std::string WinScreenCapture::diagnose() {
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return "Win32 GDI BitBlt (in-memory, silent), virtual_screen=" +
           std::to_string(vw) + "x" + std::to_string(vh);
}

} // namespace pc::win_os
