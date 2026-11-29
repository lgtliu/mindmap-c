/*
 * main.c - 思维导图（Win32 / 纯 C）
 * 交互：增删改节点、拖动、缩放、平移、保存/读取、撤销重做。
 */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <imm.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <math.h>

#include "mindmap.h"
#include "render.h"

#define BAR_H 30
#define WM_APP_ENDEDIT (WM_APP + 1)

enum {
    ID_FILE_NEW = 1001, ID_FILE_OPEN, ID_FILE_SAVE, ID_FILE_SAVEAS, ID_FILE_EXIT,
    ID_EDIT_UNDO = 1101, ID_EDIT_REDO, ID_EDIT_CHILD, ID_EDIT_SIBLING,
    ID_EDIT_DELETE, ID_EDIT_RENAME,
    ID_VIEW_FIT = 1201, ID_VIEW_ZOOMIN, ID_VIEW_ZOOMOUT, ID_VIEW_ARRANGE,
    ID_VIEW_TOGGLE,
    ID_HELP_KEYS = 1301, ID_HELP_ABOUT
};

static MmDoc     g_doc;
static MmView    g_view;
static MmHistory g_hist;
static HWND      g_hwnd;
static HWND      g_edit;
static int       g_editNode = -1;
static WNDPROC   g_editOldProc;
static int       g_hover = -1;
static int       g_dragNode = -1;
static int       g_dragMoved = 0;
static float     g_lastWX, g_lastWY;
static int       g_panning = 0;
static POINT     g_lastMouse;
static float     g_dpi = 1.0f;
static HDC       g_measureDC;
static HDC       g_memDC;      /* 复用的双缓冲 DC/位图，避免每帧创建销毁造成闪烁 */
static HBITMAP   g_memBmp;
static int       g_memHas;
static int       g_memW, g_memH;
static int       g_needFit = 1;
static int       g_mouseX, g_mouseY;
static int       g_mouseInside = 0;
static int       g_tracking = 0;

/* ------------------------------------------------------------------ */
/* 字体                                                                */
/* ------------------------------------------------------------------ */

typedef struct { int px; int bold; HFONT hf; } FontEntry;
static FontEntry g_fonts[160];
static int       g_fontCount;

HFONT mmGetFont(float worldPx, int bold)
{
    int px = (int)(worldPx + 0.5f);
    int i;
    HFONT hf;

    if (px < 6) px = 6;
    if (px > 220) px = 220;
    bold = bold ? 1 : 0;
    for (i = 0; i < g_fontCount; i++)
        if (g_fonts[i].px == px && g_fonts[i].bold == bold) return g_fonts[i].hf;

    hf = CreateFontW(-px, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL,
                     FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                     OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                     DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    if (g_fontCount >= 160) {
        DeleteObject(g_fonts[0].hf);
        memmove(&g_fonts[0], &g_fonts[1], sizeof(FontEntry) * (g_fontCount - 1));
        g_fontCount--;
    }
    g_fonts[g_fontCount].px = px;
    g_fonts[g_fontCount].bold = bold;
    g_fonts[g_fontCount].hf = hf;
    g_fontCount++;
    return hf;
}

static void measureText(const wchar_t* text, int depth, float* w, float* h)
{
    HFONT f = mmGetFont(mmFontSize(depth), depth <= 1);
    HGDIOBJ old = SelectObject(g_measureDC, f);
    SIZE sz;
    int len = text ? (int)wcslen(text) : 0;

    if (len <= 0) {
        sz.cx = 24;
        sz.cy = (LONG)mmFontSize(depth);
    } else {
        GetTextExtentPoint32W(g_measureDC, text, len, &sz);
    }
    SelectObject(g_measureDC, old);
    *w = (float)sz.cx;
    *h = (float)sz.cy;
}

/* ------------------------------------------------------------------ */
/* 视图与命中                                                          */
/* ------------------------------------------------------------------ */

static void toWorld(int mx, int my, float* wx, float* wy)
{
    *wx = ((float)mx - g_view.panX) / g_view.zoom;
    *wy = ((float)my - (float)g_view.top - g_view.panY) / g_view.zoom;
}

static void nodeScreenRect(const MmNode* n, float* x, float* y, float* w, float* h)
{
    *x = (n->x + n->ox) * g_view.zoom + g_view.panX;
    *y = (n->y + n->oy) * g_view.zoom + g_view.panY + (float)g_view.top;
    *w = n->w * g_view.zoom;
    *h = n->h * g_view.zoom;
}

static int badgeHit(int idx, float wx, float wy)
{
    const MmNode* n;
    float cx, cy, dx, dy;
    if (idx < 0) return 0;
    n = &g_doc.nodes[idx];
    if (n->firstChild < 0) return 0;
    cx = n->x + n->ox + n->w;
    cy = n->y + n->oy + n->h * 0.5f;
    dx = wx - cx;
    dy = wy - cy;
    return dx * dx + dy * dy <= 12.0f * 12.0f;
}

static int addButtonHit(int idx, float wx, float wy)
{
    const MmNode* n;
    float cx, cy, r, dx, dy;
    if (idx < 0 || idx >= g_doc.count) return 0;
    n = &g_doc.nodes[idx];
    mmAddButton(n, &cx, &cy, &r);
    dx = wx - cx;
    dy = wy - cy;
    return dx * dx + dy * dy <= (r + 5.0f) * (r + 5.0f);
}

static void zoomAt(int mx, int my, float factor)
{
    float nz = g_view.zoom * factor;
    float k;
    if (nz < 0.2f) nz = 0.2f;
    if (nz > 3.0f) nz = 3.0f;
    if (nz == g_view.zoom) return;
    k = nz / g_view.zoom;
    g_view.panX = (float)mx - ((float)mx - g_view.panX) * k;
    {
        float py = (float)my - (float)g_view.top;
        g_view.panY = py - (py - g_view.panY) * k;
    }
    g_view.zoom = nz;
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void ensureVisible(int idx)
{
    const MmNode* n;
    float x, y, w, h, m = 48.0f;
    int cw = g_view.cw, ch = g_view.ch - (int)(BAR_H * g_dpi);
    if (idx < 0) return;
    n = &g_doc.nodes[idx];
    nodeScreenRect(n, &x, &y, &w, &h);
    if (x < m) g_view.panX += m - x;
    if (y < (float)g_view.top + m) g_view.panY += (float)g_view.top + m - y;
    if (x + w > (float)cw - m) g_view.panX -= (x + w) - ((float)cw - m);
    if (y + h > (float)ch - m) g_view.panY -= (y + h) - ((float)ch - m);
}

static void selectNode(int idx)
{
    if (idx < 0 || idx >= g_doc.count || !g_doc.nodes[idx].used) return;
    g_doc.selected = idx;
    ensureVisible(idx);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

/* ------------------------------------------------------------------ */
/* 标题与文件                                                          */
/* ------------------------------------------------------------------ */

static void updateTitle(void)
{
    wchar_t buf[MAX_PATH + 64];
    const wchar_t* name = L"未命名";
    if (g_doc.path[0]) {
        const wchar_t* p = wcsrchr(g_doc.path, L'\\');
        name = p ? p + 1 : g_doc.path;
    }
    wsprintfW(buf, L"%s%s - 思维导图", name, g_doc.dirty ? L" *" : L"");
    SetWindowTextW(g_hwnd, buf);
}

static int choosePath(int save)
{
    OPENFILENAMEW ofn;
    wchar_t file[MAX_PATH];

    file[0] = 0;
    if (g_doc.path[0]) wcsncpy(file, g_doc.path, MAX_PATH - 1);

    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"思维导图文件 (*.mmap)\0*.mmap\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"mmap";
    ofn.Flags = save ? (OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST)
                     : (OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST);

    if (save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn)) {
        wcsncpy(g_doc.path, file, MAX_PATH - 1);
        g_doc.path[MAX_PATH - 1] = 0;
        return 1;
    }
    return 0;
}

static int doSave(int saveAs)
{
    if (saveAs || !g_doc.path[0]) {
        wchar_t old[MAX_PATH];
        wcscpy(old, g_doc.path);
        if (!choosePath(1)) return 0;
        if (!mmSaveDoc(&g_doc, g_doc.path)) {
            wcscpy(g_doc.path, old);
            MessageBoxW(g_hwnd, L"保存失败，请检查文件权限。", L"思维导图",
                        MB_OK | MB_ICONERROR);
            return 0;
        }
    } else {
        if (!mmSaveDoc(&g_doc, g_doc.path)) {
            MessageBoxW(g_hwnd, L"保存失败，请检查文件权限。", L"思维导图",
                        MB_OK | MB_ICONERROR);
            return 0;
        }
    }
    updateTitle();
    InvalidateRect(g_hwnd, NULL, FALSE);
    return 1;
}

static int confirmDiscard(void)
{
    int r;
    if (!g_doc.dirty) return 1;
    r = MessageBoxW(g_hwnd, L"当前思维导图尚未保存，是否保存修改？", L"思维导图",
                    MB_YESNOCANCEL | MB_ICONQUESTION);
    if (r == IDCANCEL) return 0;
    if (r == IDYES) return doSave(0);
    return 1;
}

static void actNew(void)
{
    if (g_edit) return;
    if (!confirmDiscard()) return;
    mmInitDoc(&g_doc);
    mmLayout(&g_doc);
    mmHistClear(&g_hist);
    {
        RECT rc;
        GetClientRect(g_hwnd, &rc);
        g_view.cw = rc.right;
        g_view.ch = rc.bottom;
        g_view.top = mmToolbarHeight();
    }
    mmFitView(&g_doc, &g_view, (int)(BAR_H * g_dpi));
    g_needFit = 0;
    updateTitle();
    InvalidateRect(g_hwnd, NULL, TRUE);
}

static void actOpen(void)
{
    wchar_t path[MAX_PATH];
    if (g_edit) return;
    if (!confirmDiscard()) return;

    path[0] = 0;
    {
        OPENFILENAMEW ofn;
        memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = L"思维导图文件 (*.mmap)\0*.mmap\0所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = path;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrDefExt = L"mmap";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (!GetOpenFileNameW(&ofn)) return;
    }

    if (!mmLoadDoc(&g_doc, path)) {
        MessageBoxW(g_hwnd, L"无法打开该文件。", L"思维导图", MB_OK | MB_ICONERROR);
        return;
    }
    mmHistClear(&g_hist);
    {
        RECT rc;
        GetClientRect(g_hwnd, &rc);
        g_view.cw = rc.right;
        g_view.ch = rc.bottom;
        g_view.top = mmToolbarHeight();
    }
    mmFitView(&g_doc, &g_view, (int)(BAR_H * g_dpi));
    g_needFit = 0;
    updateTitle();
    InvalidateRect(g_hwnd, NULL, TRUE);
}

/* ------------------------------------------------------------------ */
/* 编辑                                                                */
/* ------------------------------------------------------------------ */

static void commitEdit(HWND expected, int accept);

static int imeComposing(HWND hwnd)
{
    HIMC himc = ImmGetContext(hwnd);
    LONG n;
    if (!himc) return 0;
    n = ImmGetCompositionStringW(himc, GCS_COMPSTR, NULL, 0);
    ImmReleaseContext(hwnd, himc);
    return n > 0;
}

static LRESULT CALLBACK editProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN && !imeComposing(hwnd)) {
            PostMessageW(g_hwnd, WM_APP_ENDEDIT, (WPARAM)hwnd, 1);
            return 0;
        }
        if (wp == VK_TAB && !imeComposing(hwnd)) {
            PostMessageW(g_hwnd, WM_APP_ENDEDIT, (WPARAM)hwnd, 2);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            PostMessageW(g_hwnd, WM_APP_ENDEDIT, (WPARAM)hwnd, 0);
            return 0;
        }
    }
    if (msg == WM_KILLFOCUS) {
        PostMessageW(g_hwnd, WM_APP_ENDEDIT, (WPARAM)hwnd, 1);
    }
    return CallWindowProc(g_editOldProc, hwnd, msg, wp, lp);
}

static void beginEdit(int idx)
{
    float x, y, w, h;
    MmNode* n;
    HWND e;
    RECT rc;

    if (idx < 0 || idx >= g_doc.count || !g_doc.nodes[idx].used) return;
    if (g_edit) commitEdit(g_edit, 1);

    n = &g_doc.nodes[idx];
    nodeScreenRect(n, &x, &y, &w, &h);
    if (w < 90.0f) w = 90.0f;

    rc.left = (LONG)x;
    rc.top = (LONG)y;
    rc.right = (LONG)(x + w);
    rc.bottom = (LONG)(y + h);

    e = CreateWindowExW(0, L"EDIT", L"",
                        WS_CHILD | WS_VISIBLE | ES_CENTER | ES_AUTOHSCROLL,
                        rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                        g_hwnd, (HMENU)100, NULL, NULL);
    if (!e) return;

    SendMessageW(e, WM_SETFONT,
                 (WPARAM)mmGetFont(mmFontSize(n->depth) * g_view.zoom * g_dpi,
                                   n->parent < 0), TRUE);
    SetWindowTextW(e, n->text);
    g_editOldProc = (WNDPROC)SetWindowLongPtrW(e, GWLP_WNDPROC,
                                               (LONG_PTR)editProc);
    g_edit = e;
    g_editNode = idx;
    SetFocus(e);
    SendMessageW(e, EM_SETSEL, 0, -1);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void commitEdit(HWND expected, int accept)
{
    HWND e;
    int idx;
    wchar_t buf[MM_MAX_TEXT];

    if (!g_edit || (expected && g_edit != expected)) return;
    e = g_edit;
    idx = g_editNode;
    g_edit = NULL;
    g_editNode = -1;

    buf[0] = 0;
    if (accept) GetWindowTextW(e, buf, MM_MAX_TEXT);
    SetFocus(g_hwnd);
    DestroyWindow(e);

    if (accept && idx >= 0 && idx < g_doc.count && g_doc.nodes[idx].used) {
        if (buf[0] == 0)
            wcscpy(buf, g_doc.nodes[idx].parent < 0 ? L"中心主题" : L"分支主题");
        if (wcscmp(buf, g_doc.nodes[idx].text) != 0) {
            mmHistBeforeChange(&g_hist, &g_doc);
            mmSetText(&g_doc, idx, buf);
            g_doc.dirty = 1;
        }
    }
    updateTitle();
    InvalidateRect(g_hwnd, NULL, TRUE);
}

/* ------------------------------------------------------------------ */
/* 编辑动作                                                            */
/* ------------------------------------------------------------------ */

static void addChildTo(int parent)
{
    int i;
    if (g_edit) return;
    if (parent < 0 || parent >= g_doc.count) return;
    mmHistBeforeChange(&g_hist, &g_doc);
    i = mmAddNode(&g_doc, parent, L"分支主题");
    if (i < 0) return;
    mmLayout(&g_doc);
    ensureVisible(i);
    InvalidateRect(g_hwnd, NULL, TRUE);
    updateTitle();
    beginEdit(i);
}

static void actAddChild(void)
{
    addChildTo(g_doc.selected);
}

static void actAddSibling(void)
{
    int parent, i;
    if (g_edit) return;
    parent = g_doc.nodes[g_doc.selected].parent;
    if (parent < 0) {
        actAddChild();
        return;
    }
    mmHistBeforeChange(&g_hist, &g_doc);
    i = mmAddNode(&g_doc, parent, L"分支主题");
    if (i < 0) return;
    mmLayout(&g_doc);
    ensureVisible(i);
    InvalidateRect(g_hwnd, NULL, TRUE);
    updateTitle();
    beginEdit(i);
}

static void actDelete(void)
{
    if (g_edit) return;
    if (g_doc.nodes[g_doc.selected].parent < 0) return;
    mmHistBeforeChange(&g_hist, &g_doc);
    mmDeleteNode(&g_doc, g_doc.selected);
    InvalidateRect(g_hwnd, NULL, TRUE);
    updateTitle();
}

static void actToggleNode(int idx)
{
    MmNode* n;
    if (idx < 0 || idx >= g_doc.count) return;
    n = &g_doc.nodes[idx];
    if (n->firstChild < 0) return;
    mmHistBeforeChange(&g_hist, &g_doc);
    n->collapsed = !n->collapsed;
    g_doc.dirty = 1;
    mmLayout(&g_doc);
    InvalidateRect(g_hwnd, NULL, TRUE);
    updateTitle();
}

static void actArrange(void)
{
    int i;
    if (g_edit) return;
    mmHistBeforeChange(&g_hist, &g_doc);
    for (i = 0; i < g_doc.count; i++) {
        g_doc.nodes[i].ox = 0.0f;
        g_doc.nodes[i].oy = 0.0f;
    }
    g_doc.dirty = 1;
    mmLayout(&g_doc);
    InvalidateRect(g_hwnd, NULL, TRUE);
    updateTitle();
}

static void actUndo(void)
{
    if (g_edit) return;
    if (!mmHistUndo(&g_hist, &g_doc)) return;
    updateTitle();
    InvalidateRect(g_hwnd, NULL, TRUE);
}

static void actRedo(void)
{
    if (g_edit) return;
    if (!mmHistRedo(&g_hist, &g_doc)) return;
    updateTitle();
    InvalidateRect(g_hwnd, NULL, TRUE);
}

static void actFit(void)
{
    RECT rc;
    if (g_edit) return;
    GetClientRect(g_hwnd, &rc);
    g_view.cw = rc.right;
    g_view.ch = rc.bottom;
    g_view.top = mmToolbarHeight();
    mmFitView(&g_doc, &g_view, (int)(BAR_H * g_dpi));
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void navKey(int key)
{
    int s = g_doc.selected;
    int t = -1;
    MmNode* n;

    if (s < 0 || s >= g_doc.count || !g_doc.nodes[s].used) return;
    n = &g_doc.nodes[s];

    switch (key) {
    case VK_UP:    t = n->prevSibling; break;
    case VK_DOWN:  t = n->nextSibling; break;
    case VK_LEFT:  t = n->parent; break;
    case VK_RIGHT:
        if (n->firstChild >= 0) {
            if (n->collapsed) {
                mmHistBeforeChange(&g_hist, &g_doc);
                n->collapsed = 0;
                g_doc.dirty = 1;
                mmLayout(&g_doc);
            }
            t = n->firstChild;
        }
        break;
    default: break;
    }
    if (t >= 0) selectNode(t);
    else InvalidateRect(g_hwnd, NULL, FALSE);
}

/* ------------------------------------------------------------------ */
/* 演示数据                                                            */
/* ------------------------------------------------------------------ */

static void buildDemo(void)
{
    int a, b, c, b1, b2;

    mmInitDoc(&g_doc);
    wcscpy(g_doc.nodes[0].text, L"思维导图 · MindMap");

    a = mmAddNode(&g_doc, 0, L"学习");
    mmAddNode(&g_doc, a, L"C 语言");
    mmAddNode(&g_doc, a, L"数据结构");
    mmAddNode(&g_doc, a, L"算法笔记");

    b = mmAddNode(&g_doc, 0, L"工作");
    b1 = mmAddNode(&g_doc, b, L"项目计划");
    mmAddNode(&g_doc, b1, L"需求梳理");
    mmAddNode(&g_doc, b1, L"里程碑");
    b2 = mmAddNode(&g_doc, b, L"会议纪要");
    mmAddNode(&g_doc, b2, L"周会要点");

    c = mmAddNode(&g_doc, 0, L"生活");
    mmAddNode(&g_doc, c, L"健身计划");
    mmAddNode(&g_doc, c, L"旅行清单");

    g_doc.selected = 0;
    g_doc.dirty = 0;
    mmLayout(&g_doc);
}

/* ------------------------------------------------------------------ */
/* 帮助                                                                */
/* ------------------------------------------------------------------ */

static void showKeys(void)
{
    MessageBoxW(g_hwnd,
        L"操作说明\n\n"
        L"Tab            添加子主题\n"
        L"点击节点右侧＋  添加子主题\n"
        L"Enter          添加同级主题\n"
        L"Delete         删除主题（含子树）\n"
        L"F2 / 双击      重命名\n"
        L"Space          折叠 / 展开\n"
        L"方向键         在节点间移动\n"
        L"拖动节点       移动分支\n"
        L"拖动空白       平移画布\n"
        L"滚轮           以光标为中心缩放\n"
        L"Ctrl+Z / Ctrl+Y 撤销 / 重做\n"
        L"Ctrl+N/O/S     新建 / 打开 / 保存\n"
        L"Ctrl+0         适应窗口",
        L"思维导图 - 快捷键", MB_OK | MB_ICONINFORMATION);
}

static void zoomCenter(float factor)
{
    zoomAt(g_view.cw / 2,
           g_view.top + (g_view.ch - g_view.top - (int)(BAR_H * g_dpi)) / 2,
           factor);
}

static void doToolbar(int id)
{
    switch (id) {
    case MM_TB_NEW: actNew(); break;
    case MM_TB_OPEN: actOpen(); break;
    case MM_TB_SAVE: doSave(0); break;
    case MM_TB_UNDO: actUndo(); break;
    case MM_TB_REDO: actRedo(); break;
    case MM_TB_ADD_CHILD: actAddChild(); break;
    case MM_TB_ADD_SIBLING: actAddSibling(); break;
    case MM_TB_DELETE: actDelete(); break;
    case MM_TB_ARRANGE: actArrange(); break;
    case MM_TB_FIT: actFit(); break;
    case MM_TB_ZOOM_IN: zoomCenter(1.15f); break;
    case MM_TB_ZOOM_OUT: zoomCenter(1.0f / 1.15f); break;
    case MM_TB_HELP: showKeys(); break;
    default: break;
    }
}

/* ------------------------------------------------------------------ */
/* 窗口过程                                                            */
/* ------------------------------------------------------------------ */

static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        HDC screen;
        RECT rc;
        g_hwnd = hwnd;

        screen = GetDC(NULL);
        g_dpi = (float)GetDeviceCaps(screen, LOGPIXELSX) / 96.0f;
        ReleaseDC(NULL, screen);
        mmSetDpi(g_dpi);

        g_measureDC = CreateCompatibleDC(NULL);
        mmSetMeasure(measureText);
        mmHistInit(&g_hist);

        buildDemo();

        GetClientRect(hwnd, &rc);
        g_view.cw = rc.right;
        g_view.ch = rc.bottom;
        g_view.top = mmToolbarHeight();
        g_view.zoom = 1.0f;
        g_needFit = 1;

        updateTitle();
        return 0;
    }

    case WM_SIZE:
        g_view.cw = LOWORD(lp);
        g_view.ch = HIWORD(lp);
        g_view.top = mmToolbarHeight();
        if (g_needFit) {
            mmFitView(&g_doc, &g_view, (int)(BAR_H * g_dpi));
            g_needFit = 0;
        }
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        int w, h;

        GetClientRect(hwnd, &rc);
        w = rc.right;
        h = rc.bottom;
        if (w <= 0 || h <= 0) {
            EndPaint(hwnd, &ps);
            return 0;
        }
        g_view.cw = w;
        g_view.ch = h;

        if (!g_memDC) g_memDC = CreateCompatibleDC(hdc);
        if (!g_memBmp || g_memW != w || g_memH != h) {
            HBITMAP nb = CreateCompatibleBitmap(hdc, w, h);
            if (nb) {
                HBITMAP old = (HBITMAP)SelectObject(g_memDC, nb);
                if (g_memHas && old) DeleteObject(old);
                g_memBmp = nb;
                g_memHas = 1;
                g_memW = w;
                g_memH = h;
            }
        }

        if (g_memBmp) {
            mmRender(g_memDC, &g_doc, &g_view, g_hover, g_editNode,
                     g_mouseX, g_mouseY, g_mouseInside);
            BitBlt(hdc, 0, 0, w, h, g_memDC, 0, 0, SRCCOPY);
        }

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        int mx = GET_X_LPARAM(lp);
        int my = GET_Y_LPARAM(lp);
        float wx, wy;
        int hit;

        g_mouseX = mx;
        g_mouseY = my;
        g_mouseInside = 1;
        if (!g_tracking) {
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
            g_tracking = 1;
        }

        toWorld(mx, my, &wx, &wy);

        if (g_dragNode >= 0) {
            float dx = wx - g_lastWX;
            float dy = wy - g_lastWY;
            if (!g_dragMoved && (fabs(dx) > 0.4f || fabs(dy) > 0.4f)) {
                mmHistBeforeChange(&g_hist, &g_doc);
                g_dragMoved = 1;
            }
            if (g_dragMoved) {
                mmTranslateSubtree(&g_doc, g_dragNode, dx, dy);
                g_doc.dirty = 1;
                g_lastWX = wx;
                g_lastWY = wy;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        if (g_panning) {
            g_view.panX += (float)(mx - g_lastMouse.x);
            g_view.panY += (float)(my - g_lastMouse.y);
            g_lastMouse.x = mx;
            g_lastMouse.y = my;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        if (my < g_view.top) {
            if (g_hover != -1) g_hover = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        hit = mmHitTest(&g_doc, wx, wy);
        if (hit != g_hover) {
            g_hover = hit;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g_tracking = 0;
        g_mouseInside = 0;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_LBUTTONDOWN: {
        int mx = GET_X_LPARAM(lp);
        int my = GET_Y_LPARAM(lp);
        float wx, wy;
        int hit;

        if (g_edit) commitEdit(g_edit, 1);
        SetFocus(hwnd);
        if (my < g_view.top) {
            int id = mmToolbarHit(&g_view, mx, my);
            if (id) doToolbar(id);
            return 0;
        }
        toWorld(mx, my, &wx, &wy);
        hit = mmHitTest(&g_doc, wx, wy);

        if (hit >= 0) {
            g_doc.selected = hit;
            if (addButtonHit(hit, wx, wy)) {
                addChildTo(hit);
            } else if (badgeHit(hit, wx, wy)) {
                actToggleNode(hit);
            } else {
                g_dragNode = hit;
                g_dragMoved = 0;
                g_lastWX = wx;
                g_lastWY = wy;
                SetCapture(hwnd);
            }
        } else {
            g_panning = 1;
            g_lastMouse.x = mx;
            g_lastMouse.y = my;
            SetCapture(hwnd);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        int mx = GET_X_LPARAM(lp);
        int my = GET_Y_LPARAM(lp);
        float wx, wy;
        int hit;
        if (g_edit) return 0;
        if (my < g_view.top) return 0;
        toWorld(mx, my, &wx, &wy);
        hit = mmHitTest(&g_doc, wx, wy);
        if (hit >= 0 && !badgeHit(hit, wx, wy) && !addButtonHit(hit, wx, wy)) {
            g_doc.selected = hit;
            beginEdit(hit);
        }
        return 0;
    }

    case WM_LBUTTONUP:
        if (g_dragNode >= 0) {
            g_dragNode = -1;
            if (g_dragMoved) updateTitle();
            g_dragMoved = 0;
            ReleaseCapture();
        }
        if (g_panning) {
            g_panning = 0;
            ReleaseCapture();
        }
        return 0;

    case WM_RBUTTONDOWN:
        if (g_edit) return 0;
        if (GET_Y_LPARAM(lp) < g_view.top) return 0;
        g_panning = 1;
        g_lastMouse.x = GET_X_LPARAM(lp);
        g_lastMouse.y = GET_Y_LPARAM(lp);
        SetCapture(hwnd);
        return 0;

    case WM_RBUTTONUP:
        if (g_panning) {
            g_panning = 0;
            ReleaseCapture();
        }
        return 0;

    case WM_CAPTURECHANGED:
        g_dragNode = -1;
        g_dragMoved = 0;
        g_panning = 0;
        return 0;

    case WM_MOUSEWHEEL: {
        POINT pt;
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (g_edit) return 0;
        pt.x = GET_X_LPARAM(lp);
        pt.y = GET_Y_LPARAM(lp);
        ScreenToClient(hwnd, &pt);
        if (pt.y < g_view.top) return 0;
        zoomAt(pt.x, pt.y, delta > 0 ? 1.12f : 1.0f / 1.12f);
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT p;
            float wx, wy;
            int hit;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            if (g_dragNode >= 0) {
                SetCursor(LoadCursor(NULL, IDC_SIZEALL));
                return TRUE;
            }
            if (p.y < g_view.top) {
                SetCursor(LoadCursor(NULL,
                                     mmToolbarHit(&g_view, p.x, p.y) ? IDC_HAND
                                                                     : IDC_ARROW));
                return TRUE;
            }
            toWorld(p.x, p.y, &wx, &wy);
            hit = mmHitTest(&g_doc, wx, wy);
            SetCursor(LoadCursor(NULL, hit >= 0 ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_KEYDOWN: {
        int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        int shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

        if (ctrl) {
            switch (wp) {
            case 'N': actNew(); return 0;
            case 'O': actOpen(); return 0;
            case 'S': doSave(shift); return 0;
            case 'Z': actUndo(); return 0;
            case 'Y': actRedo(); return 0;
            case 'A': actAddChild(); return 0;
            case VK_RETURN: actAddChild(); return 0;
            case '0': actFit(); return 0;
            case VK_ADD:
            case VK_OEM_PLUS: zoomCenter(1.15f); return 0;
            case VK_SUBTRACT:
            case VK_OEM_MINUS: zoomCenter(1.0f / 1.15f); return 0;
            default: break;
            }
            return 0;
        }

        switch (wp) {
        case VK_TAB: actAddChild(); return 0;
        case VK_RETURN: actAddSibling(); return 0;
        case VK_DELETE: actDelete(); return 0;
        case VK_F2: beginEdit(g_doc.selected); return 0;
        case VK_SPACE: actToggleNode(g_doc.selected); return 0;
        case VK_HOME: selectNode(g_doc.root); return 0;
        case VK_UP:
        case VK_DOWN:
        case VK_LEFT:
        case VK_RIGHT: navKey((int)wp); return 0;
        default: break;
        }
        break;
    }

    case WM_APP_ENDEDIT: {
        int mode = (int)lp;
        commitEdit((HWND)wp, mode != 0);
        if (mode == 2) actAddChild();
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_FILE_NEW: actNew(); return 0;
        case ID_FILE_OPEN: actOpen(); return 0;
        case ID_FILE_SAVE: doSave(0); return 0;
        case ID_FILE_SAVEAS: doSave(1); return 0;
        case ID_FILE_EXIT: SendMessageW(hwnd, WM_CLOSE, 0, 0); return 0;
        case ID_EDIT_UNDO: actUndo(); return 0;
        case ID_EDIT_REDO: actRedo(); return 0;
        case ID_EDIT_CHILD: actAddChild(); return 0;
        case ID_EDIT_SIBLING: actAddSibling(); return 0;
        case ID_EDIT_DELETE: actDelete(); return 0;
        case ID_EDIT_RENAME: beginEdit(g_doc.selected); return 0;
        case ID_VIEW_ARRANGE: actArrange(); return 0;
        case ID_VIEW_TOGGLE: actToggleNode(g_doc.selected); return 0;
        case ID_VIEW_ZOOMIN: zoomAt(g_view.cw / 2, (g_view.ch - BAR_H) / 2, 1.15f); return 0;
        case ID_VIEW_ZOOMOUT: zoomAt(g_view.cw / 2, (g_view.ch - BAR_H) / 2, 1.0f / 1.15f); return 0;
        case ID_VIEW_FIT: actFit(); return 0;
        case ID_HELP_KEYS: showKeys(); return 0;
        case ID_HELP_ABOUT:
            MessageBoxW(hwnd,
                L"思维导图 MindMap 1.0\n\n"
                L"使用 C 语言 + Win32/GDI+ 编写的本地思维导图工具。\n"
                L"单文件 .mmap 格式，支持中文、缩放与自由布局。",
                L"关于", MB_OK | MB_ICONINFORMATION);
            return 0;
        default: break;
        }
        break;

    case WM_CLOSE:
        if (g_edit) commitEdit(g_edit, 1);
        if (!confirmDiscard()) return 0;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        mmHistFree(&g_hist);
        if (g_measureDC) DeleteDC(g_measureDC);
        if (g_memDC) {
            if (g_memHas) {
                HBITMAP tmp = CreateCompatibleBitmap(g_memDC, 1, 1);
                HBITMAP old = (HBITMAP)SelectObject(g_memDC, tmp);
                if (old) DeleteObject(old);
                if (tmp) DeleteObject(tmp);
            }
            DeleteDC(g_memDC);
            g_memDC = NULL;
            g_memBmp = NULL;
            g_memHas = 0;
        }
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ------------------------------------------------------------------ */

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmdLine, int nShow)
{
    WNDCLASSEXW wc;
    HWND hwnd;
    MSG msg;

    (void)hPrev;
    (void)cmdLine;

    SetProcessDPIAware();

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hIconSm = LoadIcon(NULL, IDI_APPLICATION);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"MindMapWindow";
    if (!RegisterClassExW(&wc)) return 1;

    mmRenderInit();

    {
        HDC screen = GetDC(NULL);
        float dpi = (float)GetDeviceCaps(screen, LOGPIXELSX) / 96.0f;
        int sw = GetSystemMetrics(SM_CXSCREEN);
        int sh = GetSystemMetrics(SM_CYSCREEN);
        int ww = (int)(1320.0f * dpi);
        int wh = (int)(860.0f * dpi);
        ReleaseDC(NULL, screen);
        if (ww > sw - 60) ww = sw - 60;
        if (wh > sh - 90) wh = sh - 90;
        if (ww < 640) ww = 640;
        if (wh < 480) wh = 480;

        hwnd = CreateWindowExW(0, L"MindMapWindow", L"思维导图",
                               WS_OVERLAPPEDWINDOW,
                               CW_USEDEFAULT, CW_USEDEFAULT, ww, wh,
                               NULL, NULL, hInst, NULL);
    }
    if (!hwnd) {
        mmRenderShutdown();
        return 1;
    }

    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    mmRenderShutdown();
    return (int)msg.wParam;
}
