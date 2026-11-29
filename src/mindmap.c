/*
 * mindmap.c - 思维导图核心模型实现
 */
#include "mindmap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ------------------------------------------------------------------ */
/* 基础参数                                                            */
/* ------------------------------------------------------------------ */

#define GAP_X   54.0f   /* 层级水平间距 */
#define GAP_Y   12.0f   /* 兄弟节点垂直间距 */

static MmMeasureFn g_measure = NULL;

static const COLORREF kPalette[MM_PALETTE] = {
    RGB( 99, 102, 241),   /* 靛蓝 */
    RGB(244,  63,  94),   /* 玫红 */
    RGB(245, 158,  11),   /* 琥珀 */
    RGB( 16, 185, 129),   /* 翠绿 */
    RGB( 14, 165, 233),   /* 天蓝 */
    RGB(139,  92, 246),   /* 紫罗兰 */
    RGB(236,  72, 153),   /* 粉红 */
    RGB( 20, 184, 166)    /* 青绿 */
};

void mmSetMeasure(MmMeasureFn fn)
{
    g_measure = fn;
}

float mmFontSize(int depth)
{
    if (depth <= 0) return 23.0f;
    if (depth == 1) return 16.0f;
    return 14.0f;
}

float mmNodeRadius(const MmNode* n)
{
    return n->parent < 0 ? n->h * 0.5f : 9.0f;
}

float mmTextPadX(const MmNode* n)
{
    if (n->parent < 0) return 24.0f;
    if (n->depth == 1) return 17.0f;
    return 13.0f;
}

float mmTextPadY(const MmNode* n)
{
    if (n->parent < 0) return 13.0f;
    if (n->depth == 1) return 9.0f;
    return 6.5f;
}

COLORREF mmColorOf(const MmDoc* d, int idx)
{
    const MmNode* n = &d->nodes[idx];
    if (n->parent < 0) return RGB(79, 70, 229);
    if (n->color < 0)  return kPalette[0];
    return kPalette[n->color % MM_PALETTE];
}

/* ------------------------------------------------------------------ */
/* 节点管理                                                            */
/* ------------------------------------------------------------------ */

void mmInitDoc(MmDoc* d)
{
    int i;
    memset(d, 0, sizeof(*d));
    for (i = 0; i < MM_MAX_NODES; i++) {
        d->nodes[i].firstChild = d->nodes[i].lastChild = -1;
        d->nodes[i].prevSibling = d->nodes[i].nextSibling = -1;
        d->nodes[i].parent = -1;
        d->nodes[i].nextFree = -1;
    }
    d->count = 1;
    d->freeList = -1;
    d->root = 0;
    d->selected = 0;
    d->dirty = 0;
    d->path[0] = 0;

    d->nodes[0].used = 1;
    d->nodes[0].depth = 0;
    d->nodes[0].color = -1;
    wcscpy(d->nodes[0].text, L"中心主题");
}

static int allocNode(MmDoc* d)
{
    int i;
    if (d->freeList >= 0) {
        i = d->freeList;
        d->freeList = d->nodes[i].nextFree;
        memset(&d->nodes[i], 0, sizeof(MmNode));
        d->nodes[i].parent = -1;
        d->nodes[i].firstChild = d->nodes[i].lastChild = -1;
        d->nodes[i].prevSibling = d->nodes[i].nextSibling = -1;
        d->nodes[i].nextFree = -1;
        d->nodes[i].used = 1;
        return i;
    }
    if (d->count >= MM_MAX_NODES) return -1;
    i = d->count++;
    memset(&d->nodes[i], 0, sizeof(MmNode));
    d->nodes[i].parent = -1;
    d->nodes[i].firstChild = d->nodes[i].lastChild = -1;
    d->nodes[i].prevSibling = d->nodes[i].nextSibling = -1;
    d->nodes[i].nextFree = -1;
    d->nodes[i].used = 1;
    return i;
}

int mmAddNode(MmDoc* d, int parent, const wchar_t* text)
{
    int i;
    MmNode* n;
    MmNode* p;

    if (parent < 0 || parent >= d->count || !d->nodes[parent].used) return -1;
    i = allocNode(d);
    if (i < 0) return -1;

    n = &d->nodes[i];
    n->parent = parent;
    n->color = -1;
    n->depth = d->nodes[parent].depth + 1;
    if (text && text[0])
        wcsncpy(n->text, text, MM_MAX_TEXT - 1);
    else
        wcscpy(n->text, L"分支主题");
    n->text[MM_MAX_TEXT - 1] = 0;

    p = &d->nodes[parent];
    n->prevSibling = p->lastChild;
    if (p->lastChild >= 0) d->nodes[p->lastChild].nextSibling = i;
    else                   p->firstChild = i;
    p->lastChild = i;
    p->collapsed = 0;

    d->selected = i;
    d->dirty = 1;
    return i;
}

static void freeSubtree(MmDoc* d, int i)
{
    int c = d->nodes[i].firstChild;
    while (c >= 0) {
        int nx = d->nodes[c].nextSibling;
        freeSubtree(d, c);
        c = nx;
    }
    d->nodes[i].used = 0;
    d->nodes[i].nextFree = d->freeList;
    d->freeList = i;
}

void mmDeleteNode(MmDoc* d, int idx)
{
    MmNode* n;
    MmNode* par;
    int p;

    if (idx < 0 || idx >= d->count || !d->nodes[idx].used) return;
    if (d->nodes[idx].parent < 0) return;   /* 根节点不可删除 */

    n = &d->nodes[idx];
    p = n->parent;
    par = &d->nodes[p];

    if (n->prevSibling >= 0) d->nodes[n->prevSibling].nextSibling = n->nextSibling;
    else                     par->firstChild = n->nextSibling;
    if (n->nextSibling >= 0) d->nodes[n->nextSibling].prevSibling = n->prevSibling;
    else                     par->lastChild = n->prevSibling;

    freeSubtree(d, idx);
    d->selected = p;
    d->dirty = 1;
    mmLayout(d);
}

void mmSetText(MmDoc* d, int idx, const wchar_t* text)
{
    if (idx < 0 || idx >= d->count || !d->nodes[idx].used) return;
    if (!text) text = L"";
    wcsncpy(d->nodes[idx].text, text, MM_MAX_TEXT - 1);
    d->nodes[idx].text[MM_MAX_TEXT - 1] = 0;
    d->dirty = 1;
    mmLayout(d);
}

int mmHasChildren(const MmDoc* d, int idx)
{
    if (idx < 0 || idx >= d->count) return 0;
    return d->nodes[idx].firstChild >= 0;
}

int mmVisible(const MmDoc* d, int idx)
{
    int p;
    if (idx < 0 || idx >= d->count || !d->nodes[idx].used) return 0;
    p = d->nodes[idx].parent;
    while (p >= 0) {
        if (d->nodes[p].collapsed) return 0;
        p = d->nodes[p].parent;
    }
    return 1;
}

void mmTranslateSubtree(MmDoc* d, int idx, float dx, float dy)
{
    int c;
    if (idx < 0 || idx >= d->count || !d->nodes[idx].used) return;
    d->nodes[idx].ox += dx;
    d->nodes[idx].oy += dy;
    for (c = d->nodes[idx].firstChild; c >= 0; c = d->nodes[c].nextSibling)
        mmTranslateSubtree(d, c, dx, dy);
}

/* ------------------------------------------------------------------ */
/* 布局                                                                */
/* ------------------------------------------------------------------ */

static void assignDepth(MmDoc* d, int i, int depth, int color)
{
    int c, k = 0;
    MmNode* n = &d->nodes[i];
    n->depth = depth;
    n->color = color;
    for (c = n->firstChild; c >= 0; c = d->nodes[c].nextSibling) {
        int cc = (depth == 0) ? (k % MM_PALETTE) : color;
        assignDepth(d, c, depth + 1, cc);
        k++;
    }
}

static void sizeNode(MmDoc* d, int i)
{
    MmNode* n = &d->nodes[i];
    float tw = 40.0f, th = mmFontSize(n->depth);
    float padx = mmTextPadX(n);
    float pady = mmTextPadY(n);
    float minw = (n->parent < 0) ? 128.0f : (n->depth == 1 ? 76.0f : 54.0f);

    if (g_measure) g_measure(n->text, n->depth, &tw, &th);
    n->w = tw + padx * 2.0f;
    if (n->w < minw) n->w = minw;
    if (n->w > 380.0f) n->w = 380.0f;
    n->h = th + pady * 2.0f;
    if (n->h < 32.0f) n->h = 32.0f;
    if (n->parent < 0 && n->h < 52.0f) n->h = 52.0f;
}

static void measureAll(MmDoc* d, int i)
{
    int c;
    sizeNode(d, i);
    for (c = d->nodes[i].firstChild; c >= 0; c = d->nodes[c].nextSibling)
        measureAll(d, c);
}

static float subtreeHeight(const MmDoc* d, int i)
{
    const MmNode* n = &d->nodes[i];
    float total = 0.0f;
    int c, cnt = 0;

    if (n->collapsed || n->firstChild < 0) return n->h;
    for (c = n->firstChild; c >= 0; c = d->nodes[c].nextSibling) {
        total += subtreeHeight(d, c);
        cnt++;
    }
    total += GAP_Y * (float)(cnt - 1);
    return total > n->h ? total : n->h;
}

static void placeNode(MmDoc* d, int i, float x, float cy)
{
    MmNode* n = &d->nodes[i];
    int c;
    float total = -GAP_Y;
    float y, cx;
    int cnt = 0;

    n->x = x;
    n->y = cy - n->h * 0.5f;

    if (n->collapsed || n->firstChild < 0) return;

    for (c = n->firstChild; c >= 0; c = d->nodes[c].nextSibling) {
        total += subtreeHeight(d, c) + GAP_Y;
        cnt++;
    }
    (void)cnt;

    y = cy - total * 0.5f;
    cx = x + n->w + GAP_X;
    for (c = n->firstChild; c >= 0; c = d->nodes[c].nextSibling) {
        float sh = subtreeHeight(d, c);
        placeNode(d, c, cx, y + sh * 0.5f);
        y += sh + GAP_Y;
    }
}

void mmLayout(MmDoc* d)
{
    if (d->root < 0 || !d->nodes[d->root].used) return;
    assignDepth(d, d->root, 0, -1);
    measureAll(d, d->root);
    placeNode(d, d->root, 0.0f, 0.0f);
}

void mmFitView(const MmDoc* d, MmView* v, int bottomBar)
{
    int i;
    float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
    float bw, bh, z, availW, availH;
    int found = 0;

    for (i = 0; i < d->count; i++) {
        const MmNode* n = &d->nodes[i];
        float x, y;
        if (!n->used || !mmVisible(d, i)) continue;
        found = 1;
        x = n->x + n->ox;
        y = n->y + n->oy;
        if (x < minx) minx = x;
        if (y < miny) miny = y;
        if (x + n->w > maxx) maxx = x + n->w;
        if (y + n->h > maxy) maxy = y + n->h;
    }
    if (!found || v->cw <= 0 || v->ch <= 0) return;

    bw = maxx - minx;
    bh = maxy - miny;
    availW = (float)v->cw - 120.0f;
    availH = (float)(v->ch - bottomBar - v->top) - 100.0f;
    if (availW < 60.0f) availW = 60.0f;
    if (availH < 60.0f) availH = 60.0f;

    z = 1.0f;
    if (bw > 1.0f && availW / bw < z) z = availW / bw;
    if (bh > 1.0f && availH / bh < z) z = availH / bh;
    if (z > 1.1f) z = 1.1f;
    if (z < 0.2f) z = 0.2f;

    v->zoom = z;
    v->panX = (float)v->cw * 0.5f - (minx + bw * 0.5f) * z;
    v->panY = (float)v->top + (float)(v->ch - bottomBar - v->top) * 0.5f -
              (miny + bh * 0.5f) * z;
}

void mmAddButton(const MmNode* n, float* cx, float* cy, float* r)
{
    /* 有子节点时让开折叠徽标，叶子节点直接贴在右边缘 */
    int hasKids = n->firstChild >= 0;
    *cx = n->x + n->ox + n->w + (hasKids ? 21.0f : 0.0f);
    *cy = n->y + n->oy + n->h * 0.5f;
    *r = hasKids ? 7.5f : 8.0f;
}

int mmHitTest(const MmDoc* d, float wx, float wy)
{
    int i, best = -1, bestDepth = -1;
    float bestArea = 1e30f;

    for (i = 0; i < d->count; i++) {
        const MmNode* n = &d->nodes[i];
        float x, y, a;
        int inside;
        if (!n->used || !mmVisible(d, i)) continue;
        x = n->x + n->ox;
        y = n->y + n->oy;
        inside = (wx >= x && wx <= x + n->w && wy >= y && wy <= y + n->h);
        if (!inside) {
            float bx, by, br, dx, dy;
            mmAddButton(n, &bx, &by, &br);
            dx = wx - bx;
            dy = wy - by;
            inside = (dx * dx + dy * dy <= (br + 5.0f) * (br + 5.0f));
        }
        if (inside) {
            a = n->w * n->h;
            if (n->depth > bestDepth || (n->depth == bestDepth && a < bestArea)) {
                best = i;
                bestDepth = n->depth;
                bestArea = a;
            }
        }
    }
    return best;
}

/* ------------------------------------------------------------------ */
/* 序列化（UTF-8 文件）                                                */
/* ------------------------------------------------------------------ */

typedef struct WBuf {
    wchar_t* p;
    int len, cap;
} WBuf;

static void wbInit(WBuf* b)
{
    b->cap = 4096;
    b->len = 0;
    b->p = (wchar_t*)malloc(sizeof(wchar_t) * b->cap);
    if (b->p) b->p[0] = 0;
}

static void wbAppend(WBuf* b, const wchar_t* s)
{
    int l = (int)wcslen(s);
    if (!b->p) return;
    if (b->len + l + 1 > b->cap) {
        while (b->len + l + 1 > b->cap) b->cap *= 2;
        b->p = (wchar_t*)realloc(b->p, sizeof(wchar_t) * b->cap);
        if (!b->p) return;
    }
    memcpy(b->p + b->len, s, sizeof(wchar_t) * (l + 1));
    b->len += l;
}

static int g_serCounter;
static int g_serMap[MM_MAX_NODES];

static void serNode(const MmDoc* d, int i, int parentSer, WBuf* b)
{
    wchar_t line[MM_MAX_TEXT + 96];
    int c;
    int id = g_serCounter++;
    const MmNode* n = &d->nodes[i];

    g_serMap[i] = id;
    wsprintfW(line, L"N %d %d %d %d %s\n", parentSer, n->collapsed,
              (int)n->ox, (int)n->oy, n->text);
    wbAppend(b, line);

    for (c = n->firstChild; c >= 0; c = d->nodes[c].nextSibling)
        serNode(d, c, id, b);
}

int mmSerialize(const MmDoc* d, wchar_t** out)
{
    WBuf b;
    *out = NULL;
    wbInit(&b);
    if (!b.p) return 0;
    wbAppend(&b, L"MINDMAP 1\n");
    g_serCounter = 0;
    serNode(d, d->root, -1, &b);
    *out = b.p;
    return 1;
}

static const wchar_t* skipSpaces(const wchar_t* s)
{
    while (*s == L' ' || *s == L'\t' || *s == L'\r') s++;
    return s;
}

static const wchar_t* readInt(const wchar_t* s, int* out)
{
    wchar_t* e;
    long v;
    s = skipSpaces(s);
    v = wcstol(s, &e, 10);
    if (e == s) return NULL;
    *out = (int)v;
    return e;
}

int mmDeserialize(MmDoc* d, const wchar_t* text)
{
    const wchar_t* p = text;
    int map[MM_MAX_NODES];
    int serial = 0, i;
    wchar_t savedPath[MAX_PATH];

    if (!text) return 0;
    wcscpy(savedPath, d->path);
    for (i = 0; i < MM_MAX_NODES; i++) map[i] = -1;

    mmInitDoc(d);

    while (*p) {
        const wchar_t* e = wcschr(p, L'\n');
        int len = e ? (int)(e - p) : (int)wcslen(p);
        wchar_t line[MM_MAX_TEXT + 160];

        if (len > MM_MAX_TEXT + 150) len = MM_MAX_TEXT + 150;
        memcpy(line, p, sizeof(wchar_t) * len);
        line[len] = 0;
        if (len > 0 && line[len - 1] == L'\r') line[len - 1] = 0;

        if (line[0] == L'N' && (line[1] == L' ' || line[1] == L'\t')) {
            const wchar_t* q = line + 1;
            const wchar_t* r;
            int pser = -1, col = 0, ox = 0, oy = 0;

            q = readInt(q, &pser);
            if (q) q = readInt(q, &col);
            if (q) q = readInt(q, &ox);
            if (q) q = readInt(q, &oy);
            if (q) {
                r = skipSpaces(q);
                if (serial == 0) {
                    MmNode* n = &d->nodes[0];
                    wcsncpy(n->text, r, MM_MAX_TEXT - 1);
                    n->text[MM_MAX_TEXT - 1] = 0;
                    n->collapsed = col ? 1 : 0;
                    n->ox = (float)ox;
                    n->oy = (float)oy;
                    map[0] = 0;
                    serial = 1;
                } else {
                    int pidx = (pser >= 0 && pser < MM_MAX_NODES) ? map[pser] : -1;
                    int idx = mmAddNode(d, pidx < 0 ? d->root : pidx, r);
                    if (idx < 0) break;
                    d->nodes[idx].collapsed = col ? 1 : 0;
                    d->nodes[idx].ox = (float)ox;
                    d->nodes[idx].oy = (float)oy;
                    if (serial < MM_MAX_NODES) map[serial] = idx;
                    serial++;
                }
            }
        }
        if (!e) break;
        p = e + 1;
    }

    wcscpy(d->path, savedPath);
    d->selected = d->root;
    d->dirty = 0;
    mmLayout(d);
    return serial > 0;
}

static int utf8FromWide(const wchar_t* w, char** out, int* outLen)
{
    int need = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char* buf;
    if (need <= 0) return 0;
    buf = (char*)malloc(need);
    if (!buf) return 0;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, need, NULL, NULL);
    *out = buf;
    *outLen = need - 1;
    return 1;
}

static wchar_t* wideFromUtf8(const char* s, int len)
{
    int need = MultiByteToWideChar(CP_UTF8, 0, s, len, NULL, 0);
    wchar_t* w;
    if (need <= 0) return NULL;
    w = (wchar_t*)malloc(sizeof(wchar_t) * (need + 1));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, len, w, need);
    w[need] = 0;
    return w;
}

int mmSaveDoc(MmDoc* d, const wchar_t* path)
{
    wchar_t* ser = NULL;
    char* utf8 = NULL;
    int len = 0;
    HANDLE h;
    DWORD written = 0;
    BYTE bom[3] = { 0xEF, 0xBB, 0xBF };

    if (!mmSerialize(d, &ser)) return 0;
    if (!utf8FromWide(ser, &utf8, &len)) {
        free(ser);
        return 0;
    }
    free(ser);

    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        free(utf8);
        return 0;
    }
    WriteFile(h, bom, 3, &written, NULL);
    if (len > 0) {
        WriteFile(h, utf8, (DWORD)len, &written, NULL);
        if (written != (DWORD)len) {
            CloseHandle(h);
            free(utf8);
            return 0;
        }
    }
    CloseHandle(h);
    free(utf8);

    wcsncpy(d->path, path, MAX_PATH - 1);
    d->path[MAX_PATH - 1] = 0;
    d->dirty = 0;
    return 1;
}

int mmLoadDoc(MmDoc* d, const wchar_t* path)
{
    HANDLE h;
    LARGE_INTEGER size;
    char* raw;
    DWORD read = 0, off = 3;
    wchar_t* wide;
    int ok;

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    GetFileSizeEx(h, &size);
    if (size.QuadPart <= 0 || size.QuadPart > 32 * 1024 * 1024) {
        CloseHandle(h);
        return 0;
    }
    raw = (char*)malloc((size_t)size.QuadPart + 1);
    if (!raw) {
        CloseHandle(h);
        return 0;
    }
    ReadFile(h, raw, (DWORD)size.QuadPart, &read, NULL);
    CloseHandle(h);
    raw[read] = 0;

    if (read >= 3 && (unsigned char)raw[0] == 0xEF &&
        (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF)
        off = 3;

    wide = wideFromUtf8(raw + off, (int)(read - off));
    free(raw);
    if (!wide) return 0;

    ok = mmDeserialize(d, wide);
    free(wide);
    if (ok) {
        wcsncpy(d->path, path, MAX_PATH - 1);
        d->path[MAX_PATH - 1] = 0;
        d->dirty = 0;
    }
    return ok;
}

/* ------------------------------------------------------------------ */
/* 撤销 / 重做                                                         */
/* ------------------------------------------------------------------ */

void mmHistInit(MmHistory* h)
{
    memset(h, 0, sizeof(*h));
}

static void freeList(wchar_t*** arr, int* count, int* cap)
{
    int i;
    if (*arr) {
        for (i = 0; i < *count; i++) free((*arr)[i]);
        free(*arr);
    }
    *arr = NULL;
    *count = 0;
    *cap = 0;
}

void mmHistFree(MmHistory* h)
{
    freeList(&h->items, &h->count, &h->cap);
    freeList(&h->redo, &h->rcount, &h->rcap);
}

static void pushItem(wchar_t*** arr, int* count, int* cap, wchar_t* item)
{
    if (!item) return;
    if (*count >= *cap) {
        int nc = *cap ? *cap * 2 : 16;
        wchar_t** na = (wchar_t**)realloc(*arr, sizeof(wchar_t*) * nc);
        if (!na) { free(item); return; }
        *arr = na;
        *cap = nc;
    }
    (*arr)[(*count)++] = item;
}

void mmHistClear(MmHistory* h)
{
    mmHistFree(h);
    mmHistInit(h);
}

void mmHistBeforeChange(MmHistory* h, const MmDoc* d)
{
    wchar_t* s = NULL;

    if (!mmSerialize(d, &s)) return;
    pushItem(&h->items, &h->count, &h->cap, s);

    if (h->count > 100) {
        free(h->items[0]);
        memmove(h->items, h->items + 1, sizeof(wchar_t*) * (h->count - 1));
        h->count--;
    }
    freeList(&h->redo, &h->rcount, &h->rcap);
}

int mmHistUndo(MmHistory* h, MmDoc* d)
{
    wchar_t* cur = NULL;
    wchar_t* prev;
    wchar_t path[MAX_PATH];

    if (h->count <= 0) return 0;
    if (!mmSerialize(d, &cur)) return 0;

    prev = h->items[--h->count];
    wcscpy(path, d->path);
    pushItem(&h->redo, &h->rcount, &h->rcap, cur);
    mmDeserialize(d, prev);
    free(prev);
    wcscpy(d->path, path);
    d->dirty = 1;
    return 1;
}

int mmHistRedo(MmHistory* h, MmDoc* d)
{
    wchar_t* cur = NULL;
    wchar_t* next;
    wchar_t path[MAX_PATH];

    if (h->rcount <= 0) return 0;
    if (!mmSerialize(d, &cur)) return 0;

    next = h->redo[--h->rcount];
    wcscpy(path, d->path);
    pushItem(&h->items, &h->count, &h->cap, cur);
    mmDeserialize(d, next);
    free(next);
    wcscpy(d->path, path);
    d->dirty = 1;
    return 1;
}
