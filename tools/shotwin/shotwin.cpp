// Capture une fenêtre (titre contenant argv[1], ou égal à argv[1] sans son « = » initial) en BMP argv[2] : diagnostic
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>
static const char* g_sub;
static HWND g_found;
static BOOL CALLBACK cb(HWND h, LPARAM) {
    char t[256];
    GetWindowTextA(h, t, sizeof t);
    if (IsWindowVisible(h) && (g_sub[0] == '=' ? !strcmp(t, g_sub + 1) : strstr(t, g_sub) != nullptr)) { g_found = h; return FALSE; }
    return TRUE;
}
int main(int argc, char** argv) {
    if (argc < 3) return 1;
    SetProcessDPIAware();  // sinon taille logique (quart de la fenêtre à 200 %)
    g_sub = argv[1];
    EnumWindows(cb, 0);
    if (!g_found) { fprintf(stderr, "fenetre introuvable\n"); return 2; }
    RECT rc; GetClientRect(g_found, &rc);
    int w = rc.right, h = rc.bottom;
    HDC wdc = GetDC(g_found), mdc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, w, h);
    SelectObject(mdc, bmp);
    bool use_screen = argc > 3;
    if (use_screen) {  // copie depuis l'écran (fenêtre visible au premier plan)
        POINT p{0, 0}; ClientToScreen(g_found, &p);
        HDC sdc = GetDC(nullptr);
        BitBlt(mdc, 0, 0, w, h, sdc, p.x, p.y, SRCCOPY);
        ReleaseDC(nullptr, sdc);
    } else {
        PrintWindow(g_found, mdc, PW_CLIENTONLY | 2);
    }
    BITMAPINFOHEADER bi{sizeof(bi), w, h, 1, 24, BI_RGB};
    int stride = (w * 3 + 3) & ~3;
    std::vector<unsigned char> px((size_t)stride * h);
    GetDIBits(mdc, bmp, 0, h, px.data(), (BITMAPINFO*)&bi, DIB_RGB_COLORS);
    FILE* f = fopen(argv[2], "wb");
    BITMAPFILEHEADER fh{0x4D42, (DWORD)(sizeof(fh) + sizeof(bi) + px.size()), 0, 0, sizeof(fh) + sizeof(bi)};
    fwrite(&fh, sizeof fh, 1, f); fwrite(&bi, sizeof bi, 1, f); fwrite(px.data(), 1, px.size(), f); fclose(f);
    printf("%dx%d\n", w, h);
}
