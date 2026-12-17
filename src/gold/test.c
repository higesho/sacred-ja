/* テスト専用（SGJP_TEST）: バックバッファ撮影と入力注入。リリース DLL には入らない。
 * コマンドは SacredJP\_cmd.txt に 1 行ずつ書く（DLL が読んだら消す）:
 *   shot <path.bmp>   次のフリップのバックバッファを保存
 *   move x y          マウス位置（ゲーム画面座標）
 *   click x y / rclick x y / dclick x y
 *   key <vk>          キーを押して離す（10 進）
 *   char <code>       WM_CHAR
 *   text <utf8>       文字列を WM_CHAR で送る
 *   hold <vk> <0|1>   キーを押しっぱなし／離す
 */
#include <windows.h>
#include <ddraw.h>
#include <stdio.h>
#include <stdint.h>

extern void sg_log(const char *fmt, ...);
extern char g_jp[MAX_PATH];
extern void *iat_hook_ex(HMODULE m, const char *dll, const char *fn, void *nf);

static HWND g_hwnd;
static int g_mx = 400, g_my = 300;
static int g_btn[3];            /* 0=L 1=R */
static int g_keydown[256];
static char g_shot[MAX_PATH];
static DWORD g_lastpoll;
static int g_scr_w = 800, g_scr_h = 600;

typedef HRESULT (WINAPI *Blt_t)(IDirectDrawSurface7 *, LPRECT, IDirectDrawSurface7 *, LPRECT, DWORD, LPDDBLTFX);
static Blt_t o_Blt;
typedef HRESULT (WINAPI *Flip_t)(IDirectDrawSurface7 *, IDirectDrawSurface7 *, DWORD);
static Flip_t o_Flip;
typedef HRESULT (WINAPI *CS_t)(IDirectDraw7 *, LPDDSURFACEDESC2, IDirectDrawSurface7 **, IUnknown *);
static CS_t o_CreateSurface;
static IDirectDrawSurface7 *g_primary, *g_back;

static void patch_vt(void **vt, int idx, void *fn, void **orig)
{
    DWORD old;
    if (vt[idx] == fn) return;
    VirtualProtect(&vt[idx], 4, PAGE_READWRITE, &old);
    if (orig && !*orig) *orig = vt[idx];
    vt[idx] = fn;
    VirtualProtect(&vt[idx], 4, old, &old);
}

static void save_surface(IDirectDrawSurface7 *s, const char *path)
{
    DDSURFACEDESC2 d; HRESULT hr; FILE *f; int x, y;
    memset(&d, 0, sizeof d); d.dwSize = sizeof d;
    hr = s->lpVtbl->Lock(s, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
    if (FAILED(hr)) { sg_log("shot lock failed %08x", hr); return; }
    f = fopen(path, "wb");
    if (f) {
        int w = d.dwWidth, h = d.dwHeight, bpp = d.ddpfPixelFormat.dwRGBBitCount;
        BITMAPFILEHEADER fh = {0}; BITMAPINFOHEADER ih = {0};
        uint8_t *row = malloc(w * 3 + 4);
        int stride = (w * 3 + 3) & ~3;
        fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + stride * h;
        ih.biSize = sizeof ih; ih.biWidth = w; ih.biHeight = h; ih.biPlanes = 1; ih.biBitCount = 24;
        fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
        for (y = h - 1; y >= 0; y--) {
            uint8_t *src = (uint8_t *)d.lpSurface + y * d.lPitch;
            memset(row, 0, stride);
            for (x = 0; x < w; x++) {
                uint32_t p; uint8_t r, g, b;
                if (bpp == 32) { p = ((uint32_t *)src)[x]; r = p >> 16; g = p >> 8; b = p; }
                else {
                    p = ((uint16_t *)src)[x];
                    if (d.ddpfPixelFormat.dwGBitMask == 0x7e0) { r = (p >> 11) << 3; g = ((p >> 5) & 63) << 2; b = (p & 31) << 3; }
                    else { r = ((p >> 10) & 31) << 3; g = ((p >> 5) & 31) << 3; b = (p & 31) << 3; }
                }
                row[x * 3] = b; row[x * 3 + 1] = g; row[x * 3 + 2] = r;
            }
            fwrite(row, stride, 1, f);
        }
        free(row);
        fclose(f);
        g_scr_w = w; g_scr_h = h;
    }
    s->lpVtbl->Unlock(s, NULL);
    sg_log("shot %s", path);
}

static LPARAM mpos(void) { return MAKELPARAM(g_mx, g_my); }

static void do_cmd(char *l)
{
    int x, y, v;
    if (!strncmp(l, "shot ", 5)) { strncpy(g_shot, l + 5, MAX_PATH - 1); return; }
    if (!g_hwnd) return;
    if (sscanf(l, "move %d %d", &x, &y) == 2) { g_mx = x; g_my = y; PostMessageA(g_hwnd, WM_MOUSEMOVE, 0, mpos()); return; }
    if (sscanf(l, "click %d %d", &x, &y) == 2) {
        g_mx = x; g_my = y; PostMessageA(g_hwnd, WM_MOUSEMOVE, 0, mpos());
        Sleep(60); g_btn[0] = 1; PostMessageA(g_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, mpos());
        Sleep(120); g_btn[0] = 0; PostMessageA(g_hwnd, WM_LBUTTONUP, 0, mpos()); return;
    }
    if (sscanf(l, "ldown %d %d", &x, &y) == 2) { g_mx = x; g_my = y; g_btn[0] = 1; PostMessageA(g_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, mpos()); return; }
    if (sscanf(l, "lup %d %d", &x, &y) == 2) { g_mx = x; g_my = y; g_btn[0] = 0; PostMessageA(g_hwnd, WM_LBUTTONUP, 0, mpos()); return; }
    if (sscanf(l, "rclick %d %d", &x, &y) == 2) {
        g_mx = x; g_my = y; PostMessageA(g_hwnd, WM_MOUSEMOVE, 0, mpos());
        Sleep(60); g_btn[1] = 1; PostMessageA(g_hwnd, WM_RBUTTONDOWN, MK_RBUTTON, mpos());
        Sleep(120); g_btn[1] = 0; PostMessageA(g_hwnd, WM_RBUTTONUP, 0, mpos()); return;
    }
    if (sscanf(l, "dclick %d %d", &x, &y) == 2) {
        g_mx = x; g_my = y;
        PostMessageA(g_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, mpos()); PostMessageA(g_hwnd, WM_LBUTTONUP, 0, mpos());
        PostMessageA(g_hwnd, WM_LBUTTONDBLCLK, MK_LBUTTON, mpos()); PostMessageA(g_hwnd, WM_LBUTTONUP, 0, mpos()); return;
    }
    if (sscanf(l, "key %d", &v) == 1) {
        UINT sc = MapVirtualKeyA(v, 0);
        g_keydown[v & 255] = 1;
        PostMessageA(g_hwnd, WM_KEYDOWN, v, 1 | (sc << 16));
        Sleep(80);
        g_keydown[v & 255] = 0;
        PostMessageA(g_hwnd, WM_KEYUP, v, 1 | (sc << 16) | 0xC0000000);
        return;
    }
    if (sscanf(l, "hold %d %d", &v, &x) == 2) {
        UINT sc = MapVirtualKeyA(v, 0);
        g_keydown[v & 255] = x;
        PostMessageA(g_hwnd, x ? WM_KEYDOWN : WM_KEYUP, v, 1 | (sc << 16) | (x ? 0 : 0xC0000000));
        return;
    }
    if (sscanf(l, "char %d", &v) == 1) { PostMessageW(g_hwnd, WM_CHAR, v, 1); return; }
    if (!strncmp(l, "text ", 5)) {
        WCHAR w[512]; int n = MultiByteToWideChar(CP_UTF8, 0, l + 5, -1, w, 512), i;
        for (i = 0; i < n - 1; i++) PostMessageW(g_hwnd, WM_CHAR, w[i], 1);
        return;
    }
}

static void poll_cmd(void)
{
    char path[MAX_PATH], line[1024]; FILE *f;
    DWORD t = GetTickCount();
    if (t - g_lastpoll < 50) return;
    g_lastpoll = t;
    sprintf(path, "%s\\_cmd.txt", g_jp);
    f = fopen(path, "r");
    if (!f) return;
    {
        char all[16384]; int n = (int)fread(all, 1, sizeof all - 1, f); char *p = all, *e;
        all[n] = 0; fclose(f); DeleteFileA(path);
        while (*p) {
            e = strchr(p, '\n'); if (e) *e = 0;
            strncpy(line, p, sizeof line - 1); line[sizeof line - 1] = 0;
            { size_t l = strlen(line); while (l && (line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = 0; }
            if (line[0]) { sg_log("cmd %s", line); do_cmd(line); }
            if (!e) break;
            p = e + 1;
        }
    }
}

static void on_present(IDirectDrawSurface7 *src)
{
    poll_cmd();
    if (g_shot[0] && src) { save_surface(src, g_shot); g_shot[0] = 0; }
}

static HRESULT WINAPI hk_Blt(IDirectDrawSurface7 *dst, LPRECT dr, IDirectDrawSurface7 *src, LPRECT sr, DWORD fl, LPDDBLTFX fx)
{
    if (dst == g_primary && g_primary) {
        on_present(src);
        return DD_OK;          /* 画面（デスクトップ）には描かない */
    }
    return o_Blt(dst, dr, src, sr, fl, fx);
}

static HRESULT WINAPI hk_Flip(IDirectDrawSurface7 *s, IDirectDrawSurface7 *t, DWORD fl)
{
    if (s == g_primary) on_present(g_back);
    return o_Flip(s, t, fl);
}

static HRESULT WINAPI hk_CreateSurface(IDirectDraw7 *dd, LPDDSURFACEDESC2 d, IDirectDrawSurface7 **out, IUnknown *u)
{
    HRESULT hr = o_CreateSurface(dd, d, out, u);
    if (SUCCEEDED(hr) && out && *out) {
        IDirectDrawSurface7 *s = *out;
        patch_vt(*(void ***)s, 5, hk_Blt, (void **)&o_Blt);
        patch_vt(*(void ***)s, 11, hk_Flip, (void **)&o_Flip);
        if (d->ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE) {
            g_primary = s;
            if (d->ddsCaps.dwCaps & DDSCAPS_FLIP) {
                DDSCAPS2 c = {0}; c.dwCaps = DDSCAPS_BACKBUFFER;
                s->lpVtbl->GetAttachedSurface(s, &c, &g_back);
            }
            sg_log("primary %p back %p caps %08x", s, g_back, d->ddsCaps.dwCaps);
        }
    }
    return hr;
}

static HRESULT (WINAPI *o_DDCreateEx)(GUID *, LPVOID *, REFIID, IUnknown *);
static HRESULT WINAPI hk_DDCreateEx(GUID *g, LPVOID *pp, REFIID iid, IUnknown *u)
{
    HRESULT hr = o_DDCreateEx(g, pp, iid, u);
    if (SUCCEEDED(hr) && pp && *pp) patch_vt(*(void ***)*pp, 6, hk_CreateSurface, (void **)&o_CreateSurface);
    sg_log("DirectDrawCreateEx -> %08x", hr);
    return hr;
}

/* マウス位置: ゲームは GetCursorPos → ScreenToClient 相当で読むので、偽の位置を返す */
static BOOL (WINAPI *o_GetCursorPos)(LPPOINT);
static BOOL WINAPI hk_GetCursorPos(LPPOINT p)
{
    POINT q = { g_mx, g_my };
    if (g_hwnd && !IsIconic(g_hwnd)) ClientToScreen(g_hwnd, &q);
    else if (g_hwnd) { /* 最小化中: 窓の復元位置の左上を原点にする */
        WINDOWPLACEMENT wp = { sizeof wp }; GetWindowPlacement(g_hwnd, &wp);
        q.x += wp.rcNormalPosition.left; q.y += wp.rcNormalPosition.top;
    }
    *p = q;
    return TRUE;
}
static SHORT (WINAPI *o_GetAsyncKeyState)(int);
static SHORT WINAPI hk_GetAsyncKeyState(int vk)
{
    if (vk == VK_LBUTTON) return g_btn[0] ? (SHORT)0x8000 : 0;
    if (vk == VK_RBUTTON) return g_btn[1] ? (SHORT)0x8000 : 0;
    if (vk >= 0 && vk < 256 && g_keydown[vk]) return (SHORT)0x8000;
    return 0;
}
static BOOL (WINAPI *o_GetClientRect)(HWND, LPRECT);
static BOOL WINAPI hk_GetClientRect(HWND h, LPRECT r)
{
    BOOL b = o_GetClientRect(h, r);
    if (h == g_hwnd && IsIconic(h)) { r->left = r->top = 0; r->right = g_scr_w; r->bottom = g_scr_h; }
    return b;
}
static BOOL (WINAPI *o_ClientToScreen)(HWND, LPPOINT);
static BOOL WINAPI hk_ClientToScreen(HWND h, LPPOINT p)
{
    if (h == g_hwnd && IsIconic(h)) {
        WINDOWPLACEMENT wp = { sizeof wp }; GetWindowPlacement(g_hwnd, &wp);
        p->x += wp.rcNormalPosition.left; p->y += wp.rcNormalPosition.top; return TRUE;
    }
    return o_ClientToScreen(h, p);
}
static HWND (WINAPI *o_GetForegroundWindow)(void);
static HWND WINAPI hk_GetForegroundWindow(void) { return g_hwnd ? g_hwnd : o_GetForegroundWindow(); }
static HWND (WINAPI *o_GetFocus)(void);
static HWND WINAPI hk_GetFocus(void) { return g_hwnd ? g_hwnd : o_GetFocus(); }
static BOOL (WINAPI *o_IsIconic)(HWND);
static BOOL WINAPI hk_IsIconic(HWND h) { return h == g_hwnd ? FALSE : o_IsIconic(h); }
static BOOL WINAPI hk_SetCursorPos(int x, int y) { (void)x; (void)y; return TRUE; }
static BOOL (WINAPI *o_ShowWindow)(HWND, int);
static BOOL WINAPI hk_ShowWindow(HWND h, int c)
{
    sg_log("ShowWindow %d", c);
    if (c == SW_SHOW || c == SW_SHOWNORMAL || c == SW_RESTORE || c == SW_SHOWMAXIMIZED) c = SW_SHOWMINNOACTIVE;
    return o_ShowWindow(h, c);
}

void test_set_hwnd(HWND h) { g_hwnd = h; }

void test_init(HMODULE m)
{
    *(void **)&o_DDCreateEx = iat_hook_ex(m, "DDRAW.dll", "DirectDrawCreateEx", hk_DDCreateEx);
    *(void **)&o_GetCursorPos = iat_hook_ex(m, "USER32.dll", "GetCursorPos", hk_GetCursorPos);
    *(void **)&o_GetAsyncKeyState = iat_hook_ex(m, "USER32.dll", "GetAsyncKeyState", hk_GetAsyncKeyState);
    *(void **)&o_GetClientRect = iat_hook_ex(m, "USER32.dll", "GetClientRect", hk_GetClientRect);
    *(void **)&o_ClientToScreen = iat_hook_ex(m, "USER32.dll", "ClientToScreen", hk_ClientToScreen);
    *(void **)&o_GetForegroundWindow = iat_hook_ex(m, "USER32.dll", "GetForegroundWindow", hk_GetForegroundWindow);
    *(void **)&o_GetFocus = iat_hook_ex(m, "USER32.dll", "GetFocus", hk_GetFocus);
    *(void **)&o_IsIconic = iat_hook_ex(m, "USER32.dll", "IsIconic", hk_IsIconic);
    *(void **)&o_ShowWindow = iat_hook_ex(m, "USER32.dll", "ShowWindow", hk_ShowWindow);
    iat_hook_ex(m, "USER32.dll", "SetCursorPos", hk_SetCursorPos);
}
