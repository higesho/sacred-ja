/* Sacred Gold 日本語化パッチ（winmm.dll 代理）
 * - コマンドラインに " unicode" を足して、ゲーム内蔵の Unicode フォント経路（cFontTTF2, TextOutW）を使わせる
 * - scripts\<言語>\global.res の読み込みを、訳を入れて作り直したファイルへ向ける
 * - 日本語フォントを非公開登録し、フォント表の書体名を差し替える
 */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <wchar.h>

void proxy_init(void);

static HMODULE g_self;
static char g_game[MAX_PATH];     /* ゲームフォルダ（末尾 \ なし） */
char g_jp[MAX_PATH];       /* <game>\SacredJP */
static int g_ok;                  /* 対応版 */

#ifdef SGJP_TEST
void sg_log(const char *fmt, ...)
{
    char path[MAX_PATH]; FILE *f; va_list ap;
    sprintf(path, "%s\\sgjp_test.log", g_jp);
    f = fopen(path, "a"); if (!f) return;
    va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f); fclose(f);
}
#define logf sg_log
void test_init(HMODULE m);
void test_set_hwnd(HWND h);
#else
#define logf(...) ((void)0)
#endif
#ifdef SGJP_SMOKE   /* リリースと同じ処理に、窓表示・撮影・入力だけを足した確認用 */
void sg_log(const char *fmt, ...) { (void)fmt; }
void test_init(HMODULE m);
void test_set_hwnd(HWND h);
#endif

/* ---- IAT フック ---- */
static void *iat_hook(HMODULE m, const char *dll, const char *fn, void *nf)
{
    BYTE *b = (BYTE *)m;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(b + nt->OptionalHeader.DataDirectory[1].VirtualAddress);
    for (; d->Name; d++) {
        IMAGE_THUNK_DATA *o, *t;
        if (_stricmp((char *)(b + d->Name), dll)) continue;
        o = (IMAGE_THUNK_DATA *)(b + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        t = (IMAGE_THUNK_DATA *)(b + d->FirstThunk);
        for (; o->u1.AddressOfData; o++, t++) {
            IMAGE_IMPORT_BY_NAME *n;
            DWORD old; void *prev;
            if (o->u1.Ordinal & IMAGE_ORDINAL_FLAG) continue;
            n = (IMAGE_IMPORT_BY_NAME *)(b + o->u1.AddressOfData);
            if (strcmp((char *)n->Name, fn)) continue;
            prev = (void *)t->u1.Function;
            VirtualProtect(&t->u1.Function, 4, PAGE_READWRITE, &old);
            t->u1.Function = (DWORD)nf;
            VirtualProtect(&t->u1.Function, 4, old, &old);
            return prev;
        }
    }
    return NULL;
}

void *iat_hook_ex(HMODULE m, const char *dll, const char *fn, void *nf) { return iat_hook(m, dll, fn, nf); }

static void wr(uint32_t a, const void *p, int n)
{
    DWORD old;
    VirtualProtect((void *)a, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)a, p, n);
    VirtualProtect((void *)a, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)a, n);
}

#ifdef SGJP_TEST
/* 切り分け用: 環境変数 SGJP_OFF に u(unicode) t(訳) f(フォント) v(描画フック) を並べると、その機能を止める */
static int off(char c) { const char *e = getenv("SGJP_OFF"); return e && strchr(e, c); }
#else
#define off(c) 0
#endif

/* ---- コマンドライン ---- */
static LPSTR (WINAPI *o_GetCommandLineA)(void);
static char g_cmd[2048];
static LPSTR WINAPI hk_GetCommandLineA(void)
{
    if (!g_cmd[0]) {
        const char *c = o_GetCommandLineA();
        _snprintf(g_cmd, sizeof g_cmd - 32, "%s", c);
#ifdef SGJP_TEST
        if (!off('u'))
#endif
        strcat(g_cmd, " unicode");
#if defined(SGJP_TEST) || defined(SGJP_SMOKE)
        if (getenv("SGJP_WIN")) strcat(g_cmd, " win");
        if (getenv("SGJP_ARGS")) { strcat(g_cmd, " "); strncat(g_cmd, getenv("SGJP_ARGS"), 200); }
#endif
    }
    return g_cmd;
}

/* ---- global.res の作り直し ---- */
typedef struct { uint32_t id, off, z, len; } ResEnt;

static void *read_all(const char *path, DWORD *n)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    void *p; DWORD r;
    if (h == INVALID_HANDLE_VALUE) return NULL;
    *n = GetFileSize(h, NULL);
    p = malloc(*n + 2);
    if (!ReadFile(h, p, *n, &r, NULL) || r != *n) { free(p); CloseHandle(h); return NULL; }
    ((char *)p)[*n] = 0; ((char *)p)[*n + 1] = 0;
    CloseHandle(h);
    return p;
}

static int cmp_id(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* text_ja.txt: "id<TAB>訳" の行（UTF-8）。\n \t \\ を使える。# で始まる行は注記 */
typedef struct { uint32_t id; WCHAR *s; int n; } Tr;

static Tr *load_tr(int *cnt)
{
    char path[MAX_PATH]; DWORD n; char *buf, *p; Tr *t; int cap = 32768, k = 0;
    sprintf(path, "%s\\text_ja.txt", g_jp);
    buf = read_all(path, &n);
    if (!buf) return NULL;
    t = malloc(sizeof(Tr) * cap);
    p = buf;
    if ((BYTE)p[0] == 0xEF && (BYTE)p[1] == 0xBB && (BYTE)p[2] == 0xBF) p += 3;
    while (*p) {
        char *e = strchr(p, '\n'), *tab, *q, *w;
        if (!e) e = p + strlen(p);
        if (e > p && e[-1] == '\r') e[-1] = 0;
        *e = 0;
        tab = strchr(p, '\t');
        if (*p != '#' && tab) {
            uint32_t id = strtoul(p, NULL, 10);
            q = tab + 1;
            for (w = q; *q; q++) {         /* エスケープを戻す */
                if (*q == '\\' && q[1]) {
                    q++;
                    *w++ = *q == 'n' ? '\n' : *q == 't' ? '\t' : *q == 'r' ? '\r' : *q;
                } else *w++ = *q;
            }
            *w = 0;
            if (k == cap) { cap *= 2; t = realloc(t, sizeof(Tr) * cap); }
            {
                int wl = MultiByteToWideChar(CP_UTF8, 0, tab + 1, -1, NULL, 0);
                t[k].id = id;
                t[k].s = malloc(wl * 2);
                t[k].n = MultiByteToWideChar(CP_UTF8, 0, tab + 1, -1, t[k].s, wl) - 1;
                k++;
            }
        }
        p = e + 1;
        if (p > buf + n) break;
    }
    free(buf);
    qsort(t, k, sizeof(Tr), cmp_id);
    *cnt = k;
    return t;
}

/* 復号済み res（UTF-16 文字列表）に訳を差し込んだ新しい res を作る */
static BYTE *build_res(const BYTE *od, DWORD on, DWORD *outn)
{
    uint32_t cnt, i; const ResEnt *ent; Tr *tr; int ntr = 0;
    BYTE *nd; DWORD nlen, pos;
    if (on < 4) return NULL;
    tr = load_tr(&ntr);
    if (!tr) return NULL;
    cnt = *(const uint32_t *)od;
    if (4 + cnt * 16 > on) return NULL;
    ent = (const ResEnt *)(od + 4);
    nlen = on * 2 + 1024 * 1024;
    nd = malloc(nlen);
    memcpy(nd, od, 4 + cnt * 16);
    pos = cnt * 16;
    for (i = 0; i < cnt; i++) {
        ResEnt *e;
        const BYTE *src = od + 4 + ent[i].off; uint32_t len = ent[i].len;
        Tr *f = bsearch(&ent[i].id, tr, ntr, sizeof(Tr), cmp_id);
        if (f) { src = (const BYTE *)f->s; len = f->n * 2; }
        if (4 + pos + len > nlen) { nlen = (4 + pos + len) * 2; nd = realloc(nd, nlen); }
        e = (ResEnt *)(nd + 4) + i;
        e->off = pos; e->len = len;
        memcpy(nd + 4 + pos, src, len);
        pos += len;
    }
    logf("res built entries=%u tr=%d size=%u", cnt, ntr, 4 + pos);
    for (i = 0; i < (uint32_t)ntr; i++) free(tr[i].s);
    free(tr);
    *outn = 4 + pos;
    return nd;
}

/* ---- テキストリソース（BINARY 107, XOR 連鎖で符号化）の差し替え ---- */
#define TEXT_RES_ID 107
static BYTE *g_res;           /* 符号化済みの新しいリソース */
static DWORD g_res_n;
static int g_res_tried;
#define FAKE_HRSRC ((HRSRC)(ULONG_PTR)0x5347a001)

static HRSRC (WINAPI *o_FindResourceA)(HMODULE, LPCSTR, LPCSTR);
static DWORD (WINAPI *o_SizeofResource)(HMODULE, HRSRC);
static HGLOBAL (WINAPI *o_LoadResource)(HMODULE, HRSRC);
static LPVOID (WINAPI *o_LockResource)(HGLOBAL);
static BOOL (WINAPI *o_FreeResource)(HGLOBAL);

static void make_text_res(HMODULE h, HRSRC r)
{
    DWORD n = o_SizeofResource(h, r), i, wn;
    const uint16_t *w; uint16_t *dec, *enc; BYTE *nd; DWORD nn;
    HGLOBAL g = o_LoadResource(h, r);
    if (!g || n < 4) return;
    w = o_LockResource(g);
    wn = n / 2;
    dec = malloc(wn * 2 + 2);
    for (i = wn - 1; i > 0; i--) dec[i] = w[i - 1] ^ w[i];
    dec[0] = w[0] ^ 0x45ad;
    nd = build_res((BYTE *)dec, wn * 2, &nn);
    free(dec);
    if (!nd) return;
    nn &= ~1u;
    enc = (uint16_t *)nd;           /* その場で符号化: w[0]=d[0]^key, w[i]=w[i-1]^d[i] */
    wn = nn / 2;
    enc[0] ^= 0x45ad;
    for (i = 1; i < wn; i++) enc[i] ^= enc[i - 1];
    g_res = nd; g_res_n = nn;
}

static HRSRC WINAPI hk_FindResourceA(HMODULE h, LPCSTR name, LPCSTR type)
{
    HRSRC r = o_FindResourceA(h, name, type);
    if (r && !IS_INTRESOURCE(type) && !lstrcmpiA(type, "BINARY") && name == MAKEINTRESOURCEA(TEXT_RES_ID)
        && (!h || h == GetModuleHandleA(NULL))) {
        if (!g_res_tried) { g_res_tried = 1; make_text_res(h, r); }
        if (g_res) return FAKE_HRSRC;
    }
    return r;
}
static DWORD WINAPI hk_SizeofResource(HMODULE h, HRSRC r) { return r == FAKE_HRSRC ? g_res_n : o_SizeofResource(h, r); }
static HGLOBAL WINAPI hk_LoadResource(HMODULE h, HRSRC r) { return r == FAKE_HRSRC ? (HGLOBAL)g_res : o_LoadResource(h, r); }
static LPVOID WINAPI hk_LockResource(HGLOBAL g) { return (g && g == (HGLOBAL)g_res) ? g_res : o_LockResource(g); }
static BOOL WINAPI hk_FreeResource(HGLOBAL g) { return (g && g == (HGLOBAL)g_res) ? FALSE : o_FreeResource(g); }

#ifdef SGJP_TEST
static HANDLE (WINAPI *o_CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static HANDLE WINAPI hk_CreateFileA(LPCSTR name, DWORD acc, DWORD sh, LPSECURITY_ATTRIBUTES sa, DWORD cd, DWORD fl, HANDLE tf)
{
    if (name) logf("open %s", name);
    return o_CreateFileA(name, acc, sh, sa, cd, fl, tf);
}
#endif

/* ---- フォント ---- */
#define FONT_TABLE 0xa1cd70   /* 8 件 × 0x44: 書体名[0x40], u16 size, u8 AA, u8 FF。0 は <system> */
#define FACE "SGJP Serif"
static void setup_font(void)
{
    char path[MAX_PATH]; int i, n;
    sprintf(path, "%s\\sgjp_font.ttf", g_jp);
    n = AddFontResourceExA(path, FR_PRIVATE, 0);
    logf("font %s -> %d", path, n);
    if (n <= 0) return;
    for (i = 1; i < 8; i++) {
        char *e = (char *)(FONT_TABLE + i * 0x44);
        char buf[0x40] = {0};
        strcpy(buf, FACE);
        wr((uint32_t)e, buf, 0x40);
    }
}

/* ---- 日本語の折り返し ----
 * エンジン（英語モード）は半角空白でしか改行しない。日本語を含む文字列は描画・計測の入口で
 * 「改行してよい字間」に半角空白を差し込み、その間だけフォントの空白幅を 0 にする。
 * 元からある空白は NBSP（見える空白）＋空白（改行位置）に置き換える。
 * cFontTTF2 の vtable: [6] 描画・計測（5 引数, 第 3 引数が文字列）, [11] 幅（1 引数）。
 */
#define VT_TTF2 0x892268
#define SPACE_W 0x200ca

static int is_cjk(unsigned c)
{
    return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF)
        || c == 0x2026 || c == 0x2025 || c == 0x2015 || c == 0x2014;
}
static int no_start(unsigned c)   /* 行頭に来てはいけない */
{
    static const wchar_t *s = L"　、。，．・：；？！゛゜ヽヾゝゞ々ーぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ）］｝」』】〕〉》…‥〜～,.:;!?)]}%’”";
    return c && wcschr(s, (wchar_t)c) != NULL;
}
static int no_end(unsigned c)     /* 行末に来てはいけない */
{
    static const wchar_t *s = L"（［｛「『【〔〈《([{‘“";
    return c && wcschr(s, (wchar_t)c) != NULL;
}
static int is_alnum_latin(unsigned c) { return (c < 0x80 && isalnum(c)) || (c >= 0xC0 && c < 0x250); }

static int has_cjk(const wchar_t *t)
{
    if (!t) return 0;
    for (; *t; t++) if (is_cjk(*t)) return 1;
    return 0;
}

/* 書式のエスケープ（\g + 16 字, \c \w \d + 8 字）の長さ。エスケープでなければ 0 */
static int esc_len(const wchar_t *t)
{
    int n, i;
    if (t[0] != '\\') return 0;
    if (t[1] == 'g') n = 18; else if (t[1] == 'c' || t[1] == 'w' || t[1] == 'd') n = 10; else return 0;
    for (i = 2; i < n; i++) if (!t[i]) return 0;
    return n;
}

/* 見える空白を NBSP＋空白にする（描画中は空白の幅を 0 にするので、空白はこの NBSP の幅で見える）。
   \w 語を閉じるための空白は幅 0 のまま（訳文の「<colorw=..>語 」） */
static wchar_t *jp_nbsp(const wchar_t *t)
{
    size_t n = wcslen(t), o = 0;
    wchar_t *r = malloc((n * 2 + 4) * sizeof(wchar_t));
    unsigned prev = 0; int inw = 0;
    while (*t) {
        int e = esc_len(t);
        if (e) {
            if (t[1] == 'w') inw = 1;
            memcpy(r + o, t, e * sizeof(wchar_t)); o += e; t += e;
            continue;
        }
        if (*t == ' ') {
            if (!inw && prev && prev != '\n') r[o++] = 0xA0;
            r[o++] = ' '; inw = 0; prev = ' '; t++;
            continue;
        }
        if (*t == '\n' || *t == '\r') { inw = 0; prev = '\n'; }
        else prev = *t;
        r[o++] = *t++;
    }
    r[o] = 0;
    return r;
}

typedef int (__fastcall *width_t)(void *self, void *edx, const wchar_t *txt);
static width_t o_width;

/* 折り返し：日本語の行分けを自分で決めて改行を入れる（ゲームの単語分けに空白を大量に渡すと、
   ゲーム側の表があふれて落ちるため）。s は jp_nbsp 済み。空白の幅は呼び出し側で 0 にしてある */
static wchar_t *jp_wrap(void *self, void *edx, const wchar_t *s, int maxw)
{
    size_t n = wcslen(s), o = 0, ls = 0, seg = 0;
    long brk = -1; int brk_sp = 0;     /* 改行を入れられる位置（out 上）と、その位置の NBSP＋空白を消すか */
    wchar_t *r = malloc((n * 2 + 8) * sizeof(wchar_t));
    unsigned prev = 0; int inw = 0;
    while (*s) {
        int e = esc_len(s);
        if (e) {
            if (s[1] == 'w') inw = 1;
            memcpy(r + o, s, e * sizeof(wchar_t)); o += e; s += e;
            continue;
        }
        if (*s == '\n' || *s == '\r') {
            r[o++] = *s++; ls = seg = o; brk = -1; prev = '\n'; inw = 0;
            continue;
        }
        if (*s == 0xA0 && s[1] == ' ') {          /* 見える空白：その手前で改行できる */
            brk = (long)o; brk_sp = 1;
            r[o++] = *s++; r[o++] = *s++; seg = o; prev = ' '; inw = 0;
            continue;
        }
        if (*s == ' ') {                          /* \w 語を閉じる幅 0 の空白：その後で改行できる */
            r[o++] = *s++; seg = o; brk = (long)o; brk_sp = 0; prev = ' '; inw = 0;
            continue;
        }
        if (!inw && prev && prev != ' ' && prev != '\n'
            && (is_cjk(prev) || is_cjk(*s)) && !no_start(*s) && !no_end(prev)
            && !(is_alnum_latin(prev) && is_alnum_latin(*s))) {
            brk = (long)seg; brk_sp = 0;
        }
        prev = *s;
        r[o++] = *s++;
        seg = o;
        {
            wchar_t keep = r[o]; int w;
            r[o] = 0; w = o_width(self, edx, r + ls); r[o] = keep;
            if (w > maxw && brk > (long)ls) {
                if (brk_sp) {                     /* NBSP＋空白を改行 1 字に置き換える */
                    memmove(r + brk + 1, r + brk + 2, (o - brk - 2) * sizeof(wchar_t));
                    r[brk] = '\n'; o -= 1;
                } else {
                    memmove(r + brk + 1, r + brk, (o - brk) * sizeof(wchar_t));
                    r[brk] = '\n'; o += 1;
                }
                ls = (size_t)brk + 1; brk = -1; seg = o;
            }
        }
    }
    r[o] = 0;
    return r;
}

/* 加工した文字列は捨てずに取っておく（ゲームが渡された文字列の場所を後まで覚えていても壊れないように）。
   同じ文字列・同じ幅・同じフォントなら同じ場所を返す。maxw < 0 は折り返しなし */
typedef struct BrEnt { struct BrEnt *next; uint32_t h; int w; void *f; wchar_t *src, *out; } BrEnt;
static BrEnt *g_br[8192];
static CRITICAL_SECTION g_brcs; static int g_brinit;
static wchar_t *jp_text(void *self, void *edx, const wchar_t *t, int maxw)
{
    uint32_t h = 2166136261u; const wchar_t *q; BrEnt *e; size_t n; void *f = maxw < 0 ? NULL : self;
    for (q = t; *q; q++) h = (h ^ *q) * 16777619u;
    if (!g_brinit) { InitializeCriticalSection(&g_brcs); g_brinit = 1; }
    EnterCriticalSection(&g_brcs);
    for (e = g_br[(h ^ (uint32_t)maxw) & 8191]; e; e = e->next)
        if (e->h == h && e->w == maxw && e->f == f && !wcscmp(e->src, t)) { LeaveCriticalSection(&g_brcs); return e->out; }
    n = wcslen(t);
    e = malloc(sizeof *e);
    e->h = h; e->w = maxw; e->f = f;
    e->src = malloc((n + 1) * sizeof(wchar_t)); memcpy(e->src, t, (n + 1) * sizeof(wchar_t));
    e->out = jp_nbsp(t);
    if (maxw >= 0) { wchar_t *x = jp_wrap(self, edx, e->out, maxw); free(e->out); e->out = x; }
    e->next = g_br[(h ^ (uint32_t)maxw) & 8191]; g_br[(h ^ (uint32_t)maxw) & 8191] = e;
    LeaveCriticalSection(&g_brcs);
    return e->out;
}

#ifdef SGJP_TEST
/* 英語のまま描かれた文字列を SacredJP\\drawn_en.txt に 1 回ずつ記録 */
static void log_drawn_en(const wchar_t *t)
{
    static uint32_t seen[8192]; static int nseen;
    uint32_t h = 2166136261u; const wchar_t *q; int low = 0, run = 0, i;
    char path[MAX_PATH], buf[4096]; FILE *f;
    if (!t) return;
    for (q = t; *q; q++) { h = (h ^ *q) * 16777619u; if (*q >= 'a' && *q <= 'z') { if (++run >= 3) low = 1; } else run = 0; }
    if (!low) return;
    if (off('l')) return;
    for (i = 0; i < nseen; i++) if (seen[i] == h) return;
    if (nseen < 8192) seen[nseen++] = h;
    sprintf(path, "%s\\drawn_en.txt", g_jp);
    if (!(f = fopen(path, "a"))) return;
    WideCharToMultiByte(CP_UTF8, 0, t, -1, buf, sizeof buf - 1, NULL, NULL); buf[sizeof buf - 1] = 0;
    for (i = 0; buf[i]; i++) if (buf[i] == '\n' || buf[i] == '\r') buf[i] = '|';
    fprintf(f, "%s\n", buf); fclose(f);
}
#else
#define log_drawn_en(t) ((void)0)
#endif

typedef int (__fastcall *draw_t)(void *self, void *edx, int a1, void *rect, const wchar_t *txt, int a4, int a5);
static draw_t o_draw;

#ifdef SGJP_TEST
/* 日本語の描画ごとに幅と枠を SacredJP\\fit.txt に 1 回ずつ記録（はみ出し調査） */
static int __fastcall o_width_fwd(void *self, void *edx, const wchar_t *txt);
static void log_fit(void *self, void *edx, int a1, void *rect, const wchar_t *txt, const wchar_t *b, int a4, int a5)
{
    static uint32_t seen[16384]; static int nseen;
    uint32_t h = 2166136261u; const wchar_t *q; int i, w; short *rc = (short *)rect;
    char path[MAX_PATH], buf[600]; FILE *f;
    for (q = txt; *q; q++) h = (h ^ *q) * 16777619u;
    h ^= (uint32_t)a1 * 31u ^ (uint32_t)a4 * 131u;
    if (off('l')) return;
    for (i = 0; i < nseen; i++) if (seen[i] == h) return;
    if (nseen < 16384) seen[nseen++] = h;
    w = o_width_fwd(self, edx, b);
    sprintf(path, "%s\\fit.txt", g_jp);
    if (!(f = fopen(path, "a"))) return;
    WideCharToMultiByte(CP_UTF8, 0, txt, -1, buf, sizeof buf - 1, NULL, NULL); buf[sizeof buf - 1] = 0;
    for (i = 0; buf[i]; i++) if (buf[i] == '\n' || buf[i] == '\r' || buf[i] == '\t') buf[i] = '|';
    fprintf(f, "%d\t%d %d %d %d %d %d\t%x\t%x\t%x\t%s\n", w, rc[0], rc[1], rc[2], rc[3], rc[4], rc[5], a1, a4, a5, buf);
    fclose(f);
}
#endif

/* 描画の戻り値は「描けた文字数」。ジャーナルはこれを足して次のページの先頭を決めるので、
   加工後の文字列 b での数 k を、元の文字列 t での位置に直して返す（ゲームは b の先頭の空白・改行を数えない） */
#define DRAW_MEASURE 0x200         /* 計測だけ（戻り値は 0） */
#define DRAW_CLIP_H  0x2000        /* 枠の高さで切る */
#define DRAW_RAWLEN  0x400000      /* 戻り値に書式のエスケープの長さも含める */
static int src_pos(const wchar_t *t, const wchar_t *b, int k, int clip)
{
    const wchar_t *t0 = t, *e = b;
    if (k <= 0) return 0;
    while (*e == ' ' || *e == '\n') e++;
    e += k;
    while (b < e && *b && *t) {
        if (*b == *t) { b++; t++; }
        else if (*b == 0xA0 && *t == ' ') b++;               /* 空白の前に足した NBSP */
        else if (*b == '\n' && *t == ' ') { b++; t++; }      /* 空白を改行に置き換えた所 */
        else if (*b == '\n') b++;                            /* 足した改行 */
        else { b++; t++; }
    }
    if (clip) while (*t == ' ' || *t == '\n' || *t == '\r') t++;   /* 次のページの頭に空行を残さない */
    return (int)(t - t0);
}

static int __fastcall hk_draw(void *self, void *edx, int a1, void *rect, const wchar_t *txt, int a4, int a5)
{
    int r; wchar_t *b; uint16_t *sw, keep; short *rc = (short *)rect;
    if (!has_cjk(txt) || off('d')) { log_drawn_en(txt); return o_draw(self, edx, a1, rect, txt, a4, a5); }
    /* 折り返し指定で枠の幅が 0 の計測（確認ダイアログが使う）は手を加えない。空白幅 0 のまま渡すと
       ゲームの行の表が空のまま削られて壊れ、後で落ちる */
    if ((a5 & 0x100) && rc[4] < 32) return o_draw(self, edx, a1, rect, txt, a4, a5);
    sw = (uint16_t *)((BYTE *)self + SPACE_W);
    keep = *sw; *sw = 0;
    /* 折り返す描画（0x100）は枠の幅（rect の 5 番目）で行を分ける */
    b = jp_text(self, edx, txt, ((a5 & 0x100) && rc[4] > 16) ? rc[4] - 2 : -1);
#ifdef SGJP_TEST
    log_fit(self, edx, a1, rect, txt, b, a4, a5);
#endif
    r = o_draw(self, edx, a1, rect, b, a4, a5 | DRAW_RAWLEN);
    *sw = keep;
    if (a5 & DRAW_MEASURE) return r;
    return src_pos(txt, b, r, a5 & DRAW_CLIP_H);
}
static int __fastcall hk_width(void *self, void *edx, const wchar_t *txt)
{
    int r; wchar_t *b; uint16_t *sw, keep;
    if (!has_cjk(txt) || off('w')) return o_width(self, edx, txt);
    sw = (uint16_t *)((BYTE *)self + SPACE_W);
    keep = *sw; *sw = 0;
    b = jp_text(self, edx, txt, -1);
    r = o_width(self, edx, b);
    *sw = keep;
    return r;
}

#ifdef SGJP_TEST
static int __fastcall o_width_fwd(void *self, void *edx, const wchar_t *txt) { return o_width(self, edx, txt); }
#endif

static void hook_font_vtable(void)
{
    void **vt = (void **)VT_TTF2;
    if ((uint32_t)vt[6] != 0x64e9c0 || (uint32_t)vt[11] != 0x650f70) { logf("vtable mismatch"); return; }
    o_draw = (draw_t)vt[6]; o_width = (width_t)vt[11];
    { void *p = hk_draw; wr((uint32_t)&vt[6], &p, 4); }
    { void *p = hk_width; wr((uint32_t)&vt[11], &p, 4); }
}

#if defined(SGJP_TEST) || defined(SGJP_SMOKE)
/* 落ちたときに、例外の場所とスタック上の exe 内の戻り先らしき値を記録する */
static LONG CALLBACK veh(EXCEPTION_POINTERS *ep)
{
    static int done;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION || done) return EXCEPTION_CONTINUE_SEARCH;
    done = 1;
    {
        CONTEXT *c = ep->ContextRecord; uint32_t *sp = (uint32_t *)c->Esp; int i, k = 0;
        char line[2048]; int o;
        o = sprintf(line, "CRASH eip=%08lx addr=%08lx eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx esp=%08lx stack:",
            c->Eip, (unsigned long)ep->ExceptionRecord->ExceptionInformation[1], c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
        __try {
            for (i = 0; i < 2048 && k < 40; i++) {
                uint32_t v = sp[i];
                if (v > 0x401000 && v < 0x880000) { o += sprintf(line + o, " %x@%d", v, i); k++; }
            }
        } __except (1) {}
        logf("%s", line);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static HWND (WINAPI *o_CreateWindowExA)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static HWND WINAPI hk_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR title, DWORD st, int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE hi, LPVOID lp)
{
    HWND r = o_CreateWindowExA(ex, cls, "SacredJP_TEST", st, x, y, w, h, p, m, hi, lp);
    test_set_hwnd(r);
    logf("CreateWindowEx cls=%s title=%s %dx%d -> %p", HIWORD(cls) ? cls : "#", title ? title : "", w, h, r);
    return r;
}
static BOOL (WINAPI *o_SetWindowTextA)(HWND, LPCSTR);
static BOOL WINAPI hk_SetWindowTextA(HWND h, LPCSTR s) { (void)s; return o_SetWindowTextA(h, "SacredJP_TEST"); }
static BOOL WINAPI hk_SetForegroundWindow(HWND h) { (void)h; return TRUE; }
static LONG WINAPI hk_ChangeDisplaySettingsA(DEVMODEA *dm, DWORD f) { (void)dm; (void)f; logf("ChangeDisplaySettings blocked"); return 0; }
#endif

static int version_ok(void)
{
    /* .data のビルド文字列（SteamStub の暗号化対象外）で版を確かめる */
    const char *s = (const char *)0xa1d87c;
    __try {
        return !memcmp(s, "Sacred (MASTER) Compiled on Oct 13 2006 at 14:26:24", 51);
    } __except (1) { return 0; }
}

static void init(void)
{
    char exe[MAX_PATH], *p;
    HMODULE m = GetModuleHandleA(NULL);
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    strcpy(g_game, exe);
    p = strrchr(g_game, '\\'); if (p) *p = 0;
    sprintf(g_jp, "%s\\SacredJP", g_game);
    if (GetFileAttributesA(g_jp) == INVALID_FILE_ATTRIBUTES) return;
    g_ok = version_ok();
    logf("---- start exe=%s ok=%d", exe, g_ok);
    if (!g_ok) return;
    *(void **)&o_GetCommandLineA = iat_hook(m, "KERNEL32.dll", "GetCommandLineA", hk_GetCommandLineA);
#ifdef SGJP_TEST
    *(void **)&o_CreateFileA = iat_hook(m, "KERNEL32.dll", "CreateFileA", hk_CreateFileA);
#endif
    if (!off('t')) {
    *(void **)&o_FindResourceA = iat_hook(m, "KERNEL32.dll", "FindResourceA", hk_FindResourceA);
    *(void **)&o_SizeofResource = iat_hook(m, "KERNEL32.dll", "SizeofResource", hk_SizeofResource);
    *(void **)&o_LoadResource = iat_hook(m, "KERNEL32.dll", "LoadResource", hk_LoadResource);
    *(void **)&o_LockResource = iat_hook(m, "KERNEL32.dll", "LockResource", hk_LockResource);
    *(void **)&o_FreeResource = iat_hook(m, "KERNEL32.dll", "FreeResource", hk_FreeResource);
    }
#if defined(SGJP_TEST) || defined(SGJP_SMOKE)
    *(void **)&o_CreateWindowExA = iat_hook(m, "USER32.dll", "CreateWindowExA", hk_CreateWindowExA);
    *(void **)&o_SetWindowTextA = iat_hook(m, "USER32.dll", "SetWindowTextA", hk_SetWindowTextA);
    iat_hook(m, "USER32.dll", "SetForegroundWindow", hk_SetForegroundWindow);
    if (getenv("SGJP_WIN")) iat_hook(m, "USER32.dll", "ChangeDisplaySettingsA", hk_ChangeDisplaySettingsA);
    test_init(m);
    AddVectoredExceptionHandler(1, veh);
#endif
    if (!off('f')) setup_font();
    if (!off('v')) hook_font_vtable();
    /* 言語表（16 バイト × 11: US DE FR SP IT PL HU JP VC RU CZ）はコマンドラインの語の末尾一致で選ばれる。
       足した "unicode" の末尾 "de" がドイツ語に当たらないよう、"DE" を当たらない語にする */
    if (!memcmp((void *)(0x899394 + 16), "DE", 3)) wr(0x899394 + 16, "D~", 3);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r)
{
    (void)r;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        proxy_init();
        init();
    }
    return TRUE;
}
