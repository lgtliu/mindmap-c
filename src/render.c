/*
 * render.c - 绘制层：现代化工具栏 + 画布 + 节点卡片（GDI+ 抗锯齿图形 + GDI 文字）
 */
#include "render.h"

#include <math.h>
#include <wchar.h>
#include <gdiplus.h>

/* 由 main.c 提供 */
HFONT mmGetFont(float worldPx, int bold);

#define ACOL(a, c) \
    ((ARGB)(((DWORD)(BYTE)(a) << 24) | \
            ((DWORD)GetRValue(c) << 16) | \
            ((DWORD)GetGValue(c) << 8) | \
            (DWORD)GetBValue(c)))

#define BAR_H 30

static ULONG_PTR g_token;
static float     g_dpi = 1.0f;

/* 画布背景（渐变 + 点阵）缓存：拖动节点时背景完全不变，直接复用可大幅降低每帧绘制开销 */
static HDC       g_bgDC;
static HBITMAP   g_bgBmp;
static int       g_bgHas;
static int       g_bgBmpW, g_bgBmpH;
static float     g_bgZoom = -1.0f, g_bgPanX = 0.0f, g_bgPanY = 0.0f;
static int       g_bgTop = -1;

void mmRenderInit(void)
{
    GdiplusStartupInput si;
    memset(&si, 0, sizeof(si));
    si.GdiplusVersion = 1;
    GdiplusStartup(&g_token, &si, NULL);
}

static void releaseBackdrop(void)
{
    if (!g_bgDC) return;
    if (g_bgHas) {
        HBITMAP tmp = CreateCompatibleBitmap(g_bgDC, 1, 1);
        HBITMAP old = (HBITMAP)SelectObject(g_bgDC, tmp);
        if (old) DeleteObject(old);
        if (tmp) DeleteObject(tmp);
    }
    DeleteDC(g_bgDC);
    g_bgDC = NULL;
    g_bgBmp = NULL;
    g_bgHas = 0;
    g_bgBmpW = g_bgBmpH = 0;
    g_bgZoom = -1.0f;
    g_bgTop = -1;
}

void mmRenderShutdown(void)
{
    releaseBackdrop();
    GdiplusShutdown(g_token);
}

void mmSetDpi(float dpi)
{
    g_dpi = dpi > 0.5f ? dpi : 1.0f;
}

int mmToolbarHeight(void)
{
    return (int)(56.0f * g_dpi);
}

/* ------------------------------------------------------------------ */
/* 基础图形                                                            */
/* ------------------------------------------------------------------ */

static void makeRoundPath(GpPath** pp, float x, float y, float w, float h, float r)
{
    float d;
    GdipCreatePath(FillModeWinding, pp);
    if (r > w * 0.5f) r = w * 0.5f;
    if (r > h * 0.5f) r = h * 0.5f;
    if (r <= 0.5f) {
        /* 直角矩形 */
        GdipAddPathRectangle(*pp, x, y, w, h);
        return;
    }
    d = r * 2.0f;
    GdipAddPathArc(*pp, x, y, d, d, 180.0f, 90.0f);
    GdipAddPathArc(*pp, x + w - d, y, d, d, 270.0f, 90.0f);
    GdipAddPathArc(*pp, x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    GdipAddPathArc(*pp, x, y + h - d, d, d, 90.0f, 90.0f);
    GdipClosePathFigure(*pp);
}

static void fillRound(GpGraphics* g, ARGB color, float x, float y, float w,
                      float h, float r)
{
    GpPath* p = NULL;
    GpSolidFill* br = NULL;
    GdipCreateSolidFill(color, &br);
    if (r <= 0.5f) {
        /* 直角矩形：半径为 0 的圆角路径是空路径，无法填充 */
        GdipFillRectangle(g, br, x, y, w, h);
    } else {
        makeRoundPath(&p, x, y, w, h, r);
        GdipFillPath(g, br, p);
        GdipDeletePath(p);
    }
    GdipDeleteBrush(br);
}

static void strokeRound(GpGraphics* g, ARGB color, float width, float x, float y,
                        float w, float h, float r)
{
    GpPath* p = NULL;
    GpPen* pen = NULL;
    makeRoundPath(&p, x, y, w, h, r);
    GdipCreatePen1(color, width, UnitPixel, &pen);
    GdipSetPenLineJoin(pen, LineJoinRound);
    GdipDrawPath(g, pen, p);
    GdipDeletePen(pen);
    GdipDeletePath(p);
}

/* ------------------------------------------------------------------ */
/* 工具栏布局                                                          */
/* ------------------------------------------------------------------ */

typedef struct TbItem { int id; float x, y, w, h; } TbItem;
typedef struct TbLayout {
    TbItem items[24];
    int    n;
    TbItem zoom, zoomOut, zoomIn, help;
} TbLayout;

/* 0 结尾；-1 表示分隔符 */
static const int kTbOrder[] = {
    MM_TB_NEW, MM_TB_OPEN, MM_TB_SAVE, -1,
    MM_TB_UNDO, MM_TB_REDO, -1,
    MM_TB_ADD_CHILD, MM_TB_ADD_SIBLING, MM_TB_DELETE, -1,
    MM_TB_ARRANGE, MM_TB_FIT, 0
};

static void tbLayout(const MmView* v, TbLayout* L)
{
    float btn = 34.0f * g_dpi;
    float gap = 4.0f * g_dpi;
    float sep = 15.0f * g_dpi;
    float pad = 16.0f * g_dpi;
    float zoomW = 120.0f * g_dpi;
    float zoomH = 30.0f * g_dpi;
    float helpS = 34.0f * g_dpi;
    float H = (float)mmToolbarHeight();
    float total = 0.0f, x, y;
    int i;

    L->n = 0;
    for (i = 0; kTbOrder[i] != 0; i++) {
        total += (kTbOrder[i] < 0) ? sep : btn;
        if (kTbOrder[i + 1] != 0) total += gap;
    }

    x = (float)v->cw - pad - helpS - 10.0f * g_dpi - zoomW - 14.0f * g_dpi - total;
    y = (H - btn) * 0.5f;

    for (i = 0; kTbOrder[i] != 0; i++) {
        TbItem* it = &L->items[L->n++];
        it->y = y;
        it->h = btn;
        if (kTbOrder[i] < 0) {
            it->id = -1;
            it->x = x;
            it->w = sep;
            x += sep + gap;
        } else {
            it->id = kTbOrder[i];
            it->x = x;
            it->w = btn;
            x += btn + gap;
        }
    }

    L->zoom.x = (float)v->cw - pad - helpS - 10.0f * g_dpi - zoomW;
    L->zoom.y = (H - zoomH) * 0.5f;
    L->zoom.w = zoomW;
    L->zoom.h = zoomH;
    L->zoom.id = 0;

    L->zoomOut = L->zoom;
    L->zoomOut.w = 34.0f * g_dpi;
    L->zoomOut.id = MM_TB_ZOOM_OUT;

    L->zoomIn = L->zoom;
    L->zoomIn.x = L->zoom.x + zoomW - 34.0f * g_dpi;
    L->zoomIn.w = 34.0f * g_dpi;
    L->zoomIn.id = MM_TB_ZOOM_IN;

    L->help.x = (float)v->cw - pad - helpS;
    L->help.y = (H - helpS) * 0.5f;
    L->help.w = helpS;
    L->help.h = helpS;
    L->help.id = MM_TB_HELP;
}

static int inRect(const TbItem* it, int mx, int my)
{
    return (float)mx >= it->x && (float)mx <= it->x + it->w &&
           (float)my >= it->y && (float)my <= it->y + it->h;
}

int mmToolbarHit(const MmView* v, int mx, int my)
{
    TbLayout L;
    int i;

    if (my < 0 || my >= mmToolbarHeight()) return 0;
    if (v->cw <= 0) return 0;
    tbLayout(v, &L);

    for (i = 0; i < L.n; i++)
        if (L.items[i].id > 0 && inRect(&L.items[i], mx, my)) return L.items[i].id;
    if (inRect(&L.zoomOut, mx, my)) return MM_TB_ZOOM_OUT;
    if (inRect(&L.zoomIn, mx, my)) return MM_TB_ZOOM_IN;
    if (inRect(&L.help, mx, my)) return MM_TB_HELP;
    return 0;
}

/* ------------------------------------------------------------------ */
/* 图标                                                                */
/* ------------------------------------------------------------------ */

static void iconLine(GpGraphics* g, GpPen* pen, float x1, float y1, float x2, float y2)
{
    GdipDrawLine(g, pen, x1, y1, x2, y2);
}

static void drawIcon(GpGraphics* g, int id, float cx, float cy, float s, ARGB col)
{
    float u = s / 18.0f;
    float lw = fmaxf(1.15f, 1.6f * g_dpi);
    GpPen* pen = NULL;

    GdipCreatePen1(col, lw, UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    GdipSetPenLineJoin(pen, LineJoinRound);

    switch (id) {
    case MM_TB_NEW:
        strokeRound(g, col, lw, cx - 6 * u, cy - 8 * u, 12 * u, 16 * u, 2.4f * u);
        iconLine(g, pen, cx - 3 * u, cy, cx + 3 * u, cy);
        iconLine(g, pen, cx, cy - 3 * u, cx, cy + 3 * u);
        break;

    case MM_TB_OPEN: {
        GpPath* p = NULL;
        GdipCreatePath(FillModeWinding, &p);
        GdipAddPathLine(p, cx - 8 * u, cy + 5 * u, cx - 8 * u, cy - 5 * u);
        GdipAddPathLine(p, cx - 8 * u, cy - 5 * u, cx - 2 * u, cy - 5 * u);
        GdipAddPathLine(p, cx - 2 * u, cy - 5 * u, cx, cy - 2.5f * u);
        GdipAddPathLine(p, cx, cy - 2.5f * u, cx + 8 * u, cy - 2.5f * u);
        GdipAddPathLine(p, cx + 8 * u, cy - 2.5f * u, cx + 8 * u, cy + 5 * u);
        GdipAddPathLine(p, cx + 8 * u, cy + 5 * u, cx - 8 * u, cy + 5 * u);
        GdipDrawPath(g, pen, p);
        GdipDeletePath(p);
        break;
    }

    case MM_TB_SAVE:
        strokeRound(g, col, lw, cx - 7 * u, cy - 7 * u, 14 * u, 14 * u, 2.4f * u);
        GdipDrawRectangle(g, pen, cx - 2.6f * u, cy - 7 * u, 5.2f * u, 4 * u);
        GdipDrawRectangle(g, pen, cx - 4 * u, cy + 1 * u, 8 * u, 5 * u);
        break;

    case MM_TB_UNDO:
    case MM_TB_REDO: {
        float m = (id == MM_TB_UNDO) ? -1.0f : 1.0f;
        GdipDrawBezier(g, pen, cx + 7 * u * m, cy + 5 * u,
                       cx + 7 * u * m, cy - 3 * u,
                       cx + 1 * u * m, cy - 6 * u,
                       cx - 4 * u * m, cy - 3 * u);
        iconLine(g, pen, cx - 4 * u * m, cy - 3 * u,
                 cx - 1 * u * m, cy - 5.5f * u);
        iconLine(g, pen, cx - 4 * u * m, cy - 3 * u,
                 cx - 1 * u * m, cy - 0.5f * u);
        break;
    }

    case MM_TB_ADD_CHILD:
        strokeRound(g, col, lw, cx - 8 * u, cy - 3 * u, 6 * u, 6 * u, 1.6f * u);
        iconLine(g, pen, cx - 2 * u, cy, cx + 2 * u, cy);
        iconLine(g, pen, cx + 2 * u, cy, cx + 8 * u, cy);
        iconLine(g, pen, cx + 5 * u, cy - 3 * u, cx + 5 * u, cy + 3 * u);
        break;

    case MM_TB_ADD_SIBLING:
        strokeRound(g, col, lw, cx - 8 * u, cy - 7.5f * u, 5.5f * u, 5 * u, 1.5f * u);
        strokeRound(g, col, lw, cx - 8 * u, cy + 2.5f * u, 5.5f * u, 5 * u, 1.5f * u);
        iconLine(g, pen, cx + 2 * u, cy, cx + 8 * u, cy);
        iconLine(g, pen, cx + 5 * u, cy - 3 * u, cx + 5 * u, cy + 3 * u);
        break;

    case MM_TB_DELETE:
        iconLine(g, pen, cx - 7 * u, cy - 5 * u, cx + 7 * u, cy - 5 * u);
        iconLine(g, pen, cx - 2.5f * u, cy - 7.5f * u, cx + 2.5f * u, cy - 7.5f * u);
        iconLine(g, pen, cx - 5 * u, cy - 5 * u, cx - 4 * u, cy + 7 * u);
        iconLine(g, pen, cx - 4 * u, cy + 7 * u, cx + 4 * u, cy + 7 * u);
        iconLine(g, pen, cx + 4 * u, cy + 7 * u, cx + 5 * u, cy - 5 * u);
        iconLine(g, pen, cx - 1.5f * u, cy - 2 * u, cx - 1.5f * u, cy + 4 * u);
        iconLine(g, pen, cx + 1.5f * u, cy - 2 * u, cx + 1.5f * u, cy + 4 * u);
        break;

    case MM_TB_ARRANGE: {
        GpSolidFill* br = NULL;
        GdipCreateSolidFill(col, &br);
        GdipFillEllipse(g, br, cx - 7.6f * u, cy - 2.2f * u, 4.4f * u, 4.4f * u);
        GdipFillEllipse(g, br, cx + 3.4f * u, cy - 7.4f * u, 3.4f * u, 3.4f * u);
        GdipFillEllipse(g, br, cx + 3.4f * u, cy - 1.5f * u, 3.4f * u, 3.4f * u);
        GdipFillEllipse(g, br, cx + 3.4f * u, cy + 4.2f * u, 3.4f * u, 3.4f * u);
        GdipDeleteBrush(br);
        iconLine(g, pen, cx - 3.2f * u, cy, cx + 4 * u, cy - 5.6f * u);
        iconLine(g, pen, cx - 3.2f * u, cy, cx + 4 * u, cy);
        iconLine(g, pen, cx - 3.2f * u, cy, cx + 4 * u, cy + 5.6f * u);
        break;
    }

    case MM_TB_FIT: {
        GpPath* p = NULL;
        int sx, sy;
        GdipCreatePath(FillModeWinding, &p);
        for (sx = -1; sx <= 1; sx += 2) {
            for (sy = -1; sy <= 1; sy += 2) {
                GdipAddPathLine(p, cx + sx * 7 * u, cy + sy * 3.2f * u,
                                cx + sx * 7 * u, cy + sy * 7 * u);
                GdipAddPathLine(p, cx + sx * 7 * u, cy + sy * 7 * u,
                                cx + sx * 3.2f * u, cy + sy * 7 * u);
            }
        }
        GdipDrawPath(g, pen, p);
        GdipDeletePath(p);
        break;
    }

    case MM_TB_ZOOM_OUT:
        iconLine(g, pen, cx - 5 * u, cy, cx + 5 * u, cy);
        break;

    case MM_TB_ZOOM_IN:
        iconLine(g, pen, cx - 5 * u, cy, cx + 5 * u, cy);
        iconLine(g, pen, cx, cy - 5 * u, cx, cy + 5 * u);
        break;

    default:
        break;
    }

    GdipDeletePen(pen);
}

/* ------------------------------------------------------------------ */
/* 工具栏绘制                                                          */
/* ------------------------------------------------------------------ */

static void drawLogo(GpGraphics* g, float x, float y, float s)
{
    float u = s / 30.0f;
    float cx = x + s * 0.5f, cy = y + s * 0.5f;
    GpPen* pen = NULL;
    GpSolidFill* br = NULL;
    GpLineGradient* grad = NULL;
    PointF p1, p2;

    p1.X = x; p1.Y = y;
    p2.X = x + s; p2.Y = y + s;
    if (GdipCreateLineBrush(&p1, &p2, ACOL(255, RGB(79, 70, 229)),
                            ACOL(255, RGB(139, 92, 246)), WrapModeTile, &grad) == 0) {
        GpPath* p = NULL;
        makeRoundPath(&p, x, y, s, s, 8.0f * u);
        GdipFillPath(g, grad, p);
        GdipDeletePath(p);
        GdipDeleteBrush(grad);
    } else {
        fillRound(g, ACOL(255, RGB(79, 70, 229)), x, y, s, s, 8.0f * u);
    }

    /* 白色小思维导图符号 */
    GdipCreatePen1(ACOL(200, RGB(255, 255, 255)), 1.3f * u, UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    iconLine(g, pen, cx - 1 * u, cy, cx + 5 * u, cy - 6 * u);
    iconLine(g, pen, cx - 1 * u, cy, cx + 5 * u, cy + 6 * u);
    iconLine(g, pen, cx - 1 * u, cy, cx - 7 * u, cy);
    GdipDeletePen(pen);

    GdipCreateSolidFill(ACOL(255, RGB(255, 255, 255)), &br);
    GdipFillEllipse(g, br, cx - 3.6f * u, cy - 2.6f * u, 5.2f * u, 5.2f * u);
    GdipFillEllipse(g, br, cx + 4.2f * u, cy - 7.4f * u, 3.4f * u, 3.4f * u);
    GdipFillEllipse(g, br, cx + 4.2f * u, cy + 4.0f * u, 3.4f * u, 3.4f * u);
    GdipFillEllipse(g, br, cx - 8.4f * u, cy - 1.7f * u, 3.4f * u, 3.4f * u);
    GdipDeleteBrush(br);
}

static void drawToolbar(GpGraphics* g, const MmView* v, int hot)
{
    float H = (float)mmToolbarHeight();
    float pad = 16.0f * g_dpi;
    float logo = 30.0f * g_dpi;
    TbLayout L;
    int i;
    GpPen* pen = NULL;

    fillRound(g, ACOL(255, RGB(255, 255, 255)), 0, 0, (float)v->cw, H, 0.0f);

    /* 底部分隔线 */
    {
        GpSolidFill* br = NULL;
        GdipCreateSolidFill(ACOL(255, RGB(231, 235, 243)), &br);
        GdipFillRectangleI(g, br, 0, (int)H - 1, v->cw, 1);
        GdipDeleteBrush(br);
    }

    drawLogo(g, pad, (H - logo) * 0.5f, logo);

    tbLayout(v, &L);

    for (i = 0; i < L.n; i++) {
        TbItem* it = &L.items[i];
        if (it->id < 0) {
            GdipCreatePen1(ACOL(255, RGB(230, 234, 242)), 1.0f, UnitPixel, &pen);
            GdipDrawLine(g, pen, it->x + it->w * 0.5f, it->y + it->h * 0.3f,
                         it->x + it->w * 0.5f, it->y + it->h * 0.7f);
            GdipDeletePen(pen);
            continue;
        }
        if (it->id == hot)
            fillRound(g, ACOL(255, RGB(238, 242, 255)), it->x, it->y,
                      it->w, it->h, 9.0f * g_dpi);
        drawIcon(g, it->id, it->x + it->w * 0.5f, it->y + it->h * 0.5f,
                 18.0f * g_dpi,
                 it->id == hot ? ACOL(255, RGB(79, 70, 229))
                               : ACOL(255, RGB(100, 116, 139)));
    }

    /* 缩放胶囊 */
    fillRound(g, ACOL(255, RGB(248, 250, 252)), L.zoom.x, L.zoom.y,
              L.zoom.w, L.zoom.h, L.zoom.h * 0.5f);
    strokeRound(g, ACOL(255, RGB(229, 234, 242)), 1.0f, L.zoom.x, L.zoom.y,
                L.zoom.w, L.zoom.h, L.zoom.h * 0.5f);
    drawIcon(g, MM_TB_ZOOM_OUT, L.zoomOut.x + L.zoomOut.w * 0.5f,
             L.zoom.y + L.zoom.h * 0.5f, 16.0f * g_dpi,
             ACOL(255, RGB(100, 116, 139)));
    drawIcon(g, MM_TB_ZOOM_IN, L.zoomIn.x + L.zoomIn.w * 0.5f,
             L.zoom.y + L.zoom.h * 0.5f, 16.0f * g_dpi,
             ACOL(255, RGB(100, 116, 139)));

    /* 帮助按钮 */
    if (hot == MM_TB_HELP)
        fillRound(g, ACOL(255, RGB(238, 242, 255)), L.help.x, L.help.y,
                  L.help.w, L.help.h, L.help.h * 0.5f);
    strokeRound(g, ACOL(255, RGB(226, 232, 240)), 1.2f, L.help.x + 3, L.help.y + 3,
                L.help.w - 6, L.help.h - 6, (L.help.h - 6) * 0.5f);
}

/* ------------------------------------------------------------------ */
/* 画布与节点                                                          */
/* ------------------------------------------------------------------ */

static void drawBackground(GpGraphics* g, HDC hdc, const MmView* v)
{
    GpLineGradient* grad = NULL;
    PointF p1, p2;

    p1.X = 0.0f; p1.Y = (REAL)v->top;
    p2.X = 0.0f; p2.Y = (REAL)v->ch;
    if (GdipCreateLineBrush(&p1, &p2, ACOL(255, RGB(250, 251, 255)),
                            ACOL(255, RGB(242, 245, 252)),
                            WrapModeTile, &grad) == 0) {
        GdipFillRectangleI(g, grad, 0, v->top, v->cw, v->ch - v->top);
        GdipDeleteBrush(grad);
    } else {
        HBRUSH b = CreateSolidBrush(RGB(247, 249, 253));
        RECT rc;
        rc.left = 0; rc.top = v->top; rc.right = v->cw; rc.bottom = v->ch;
        FillRect(hdc, &rc, b);
        DeleteObject(b);
    }

    {
        float sp = 26.0f * v->zoom;
        if (sp >= 13.0f) {
            float x0 = fmodf(v->panX, sp);
            float y0 = fmodf(v->panY + (float)v->top, sp) + (float)v->top;
            float x, y, r = 1.1f;
            GpSolidFill* dotBrush = NULL;
            GdipCreateSolidFill(ACOL(34, RGB(100, 116, 139)), &dotBrush);
            for (y = y0; y < (float)(v->ch - BAR_H * g_dpi); y += sp)
                for (x = x0; x < (float)v->cw; x += sp)
                    GdipFillEllipse(g, dotBrush, x - r, y - r, r * 2.0f, r * 2.0f);
            GdipDeleteBrush(dotBrush);
        }
    }
}

/* 获取画布背景缓存：尺寸/缩放/平移未变化时直接复用，拖动节点时可避免重绘上千个点 */
static HDC backdropFor(HDC ref, const MmView* v)
{
    int repaint = 0;
    GpGraphics* bg = NULL;

    if (v->cw <= 0 || v->ch <= 0) return NULL;
    if (!g_bgDC) g_bgDC = CreateCompatibleDC(ref);
    if (!g_bgDC) return NULL;

    if (!g_bgBmp || g_bgBmpW != v->cw || g_bgBmpH != v->ch) {
        /* 只有尺寸变化才重建位图，避免每帧创建/销毁大位图 */
        HBITMAP nb = CreateCompatibleBitmap(ref, v->cw, v->ch);
        HBITMAP old;
        if (!nb) return NULL;
        old = (HBITMAP)SelectObject(g_bgDC, nb);
        if (g_bgHas && old) DeleteObject(old);
        g_bgBmp = nb;
        g_bgHas = 1;
        g_bgBmpW = v->cw;
        g_bgBmpH = v->ch;
        repaint = 1;
    } else if (g_bgZoom != v->zoom || g_bgPanX != v->panX ||
               g_bgPanY != v->panY || g_bgTop != v->top) {
        repaint = 1;
    }
    if (!repaint) return g_bgDC;

    g_bgZoom = v->zoom;
    g_bgPanX = v->panX;
    g_bgPanY = v->panY;
    g_bgTop = v->top;

    {
        RECT rc;
        rc.left = 0; rc.top = 0; rc.right = v->cw; rc.bottom = v->ch;
        FillRect(g_bgDC, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
    }
    if (GdipCreateFromHDC(g_bgDC, &bg) == 0) {
        GdipSetSmoothingMode(bg, SmoothingModeAntiAlias);
        GdipSetPixelOffsetMode(bg, PixelOffsetModeHalf);
        GdipSetCompositingQuality(bg, CompositingQualityHighQuality);
        drawBackground(bg, g_bgDC, v);
        GdipFlush(bg, FlushIntentionSync);
        GdipDeleteGraphics(bg);
    }
    return g_bgDC;
}

static void nodeScreenRect(const MmView* v, const MmNode* n, float* x, float* y,
                           float* w, float* h)
{
    *x = (n->x + n->ox) * v->zoom + v->panX;
    *y = (n->y + n->oy) * v->zoom + v->panY + (float)v->top;
    *w = n->w * v->zoom;
    *h = n->h * v->zoom;
}

static void drawConnectors(GpGraphics* g, const MmDoc* d, const MmView* v, int i)
{
    int c;
    const MmNode* n = &d->nodes[i];

    if (n->collapsed) return;

    for (c = n->firstChild; c >= 0; c = d->nodes[c].nextSibling) {
        const MmNode* ch = &d->nodes[c];
        float px, py, pw, ph, cx, cy, cw, chh;
        float x1, y1, x4, y4, dx, width;
        GpPen* pen = NULL;
        COLORREF col = mmColorOf(d, c);

        nodeScreenRect(v, n, &px, &py, &pw, &ph);
        nodeScreenRect(v, ch, &cx, &cy, &cw, &chh);

        x1 = px + pw;
        y1 = py + ph * 0.5f;
        x4 = cx;
        y4 = cy + chh * 0.5f;
        dx = (x4 - x1) * 0.55f;
        if (dx > -26.0f && dx < 26.0f) dx = 26.0f;

        width = v->zoom * (n->parent < 0 ? 2.9f : 2.0f);
        if (width < 1.2f) width = 1.2f;

        GdipCreatePen1(ACOL(200, col), width, UnitPixel, &pen);
        GdipSetPenStartCap(pen, LineCapRound);
        GdipSetPenEndCap(pen, LineCapRound);
        GdipDrawBezier(g, pen, x1, y1, x1 + dx, y1, x4 - dx, y4, x4, y4);
        GdipDeletePen(pen);

        drawConnectors(g, d, v, c);
    }
}

static float nodeRadius(const MmNode* n)
{
    return n->parent < 0 ? n->h * 0.5f : (n->depth == 1 ? 11.0f : 9.5f);
}

static void drawNode(GpGraphics* g, const MmDoc* d, const MmView* v, int i)
{
    const MmNode* n = &d->nodes[i];
    float x, y, w, h, r;
    COLORREF col = mmColorOf(d, i);

    nodeScreenRect(v, n, &x, &y, &w, &h);
    r = nodeRadius(n) * v->zoom;

    /* 柔和投影（三层） */
    fillRound(g, ACOL(14, RGB(30, 41, 59)), x + 0.5f, y + 2.0f, w, h, r);
    fillRound(g, ACOL(8, RGB(30, 41, 59)), x - 0.5f, y + 4.5f, w + 1.0f, h + 1.0f, r + 1.0f);
    fillRound(g, ACOL(4, RGB(30, 41, 59)), x - 1.0f, y + 7.0f, w + 2.0f, h + 1.0f, r + 2.0f);

    if (n->parent < 0) {
        GpLineGradient* grad = NULL;
        PointF p1, p2;
        p1.X = x; p1.Y = y;
        p2.X = x + w; p2.Y = y + h;
        if (GdipCreateLineBrush(&p1, &p2, ACOL(255, RGB(79, 70, 229)),
                                ACOL(255, RGB(139, 92, 246)),
                                WrapModeTile, &grad) == 0) {
            GpPath* p = NULL;
            makeRoundPath(&p, x, y, w, h, r);
            GdipFillPath(g, grad, p);
            GdipDeletePath(p);
            GdipDeleteBrush(grad);
        } else {
            fillRound(g, ACOL(255, RGB(79, 70, 229)), x, y, w, h, r);
        }
    } else {
        fillRound(g, ACOL(255, RGB(255, 255, 255)), x, y, w, h, r);
        if (n->depth == 1)
            strokeRound(g, ACOL(255, col), fmaxf(1.6f, 2.0f * v->zoom), x, y, w, h, r);
        else
            strokeRound(g, ACOL(115, col), fmaxf(1.0f, 1.25f * v->zoom), x, y, w, h, r);
    }
}

static void drawSelection(GpGraphics* g, const MmDoc* d, const MmView* v,
                          int idx, int hover)
{
    const MmNode* n;
    float x, y, w, h, r;
    COLORREF col;

    if (idx < 0) return;
    n = &d->nodes[idx];
    col = mmColorOf(d, idx);
    nodeScreenRect(v, n, &x, &y, &w, &h);
    r = nodeRadius(n) * v->zoom;

    if (hover) {
        strokeRound(g, ACOL(70, col), fmaxf(1.0f, 1.6f * v->zoom),
                    x - 3.0f, y - 3.0f, w + 6.0f, h + 6.0f, r + 3.0f);
    } else {
        strokeRound(g, ACOL(38, col), fmaxf(2.0f, 5.0f * v->zoom),
                    x - 5.0f, y - 5.0f, w + 10.0f, h + 10.0f, r + 5.0f);
        strokeRound(g, ACOL(225, col), fmaxf(1.4f, 2.2f * v->zoom),
                    x - 3.5f, y - 3.5f, w + 7.0f, h + 7.0f, r + 3.5f);
    }
}

static void drawBadge(GpGraphics* g, const MmDoc* d, const MmView* v, int i)
{
    const MmNode* n = &d->nodes[i];
    float x, y, w, h, cx, cy, rad;
    COLORREF col;
    GpSolidFill* br = NULL;
    GpPen* pen = NULL;

    if (n->firstChild < 0) return;
    nodeScreenRect(v, n, &x, &y, &w, &h);
    cx = x + w;
    cy = y + h * 0.5f;
    rad = fmaxf(5.0f, 8.0f * v->zoom);
    col = mmColorOf(d, i);

    GdipCreateSolidFill(ACOL(255, col), &br);
    GdipFillEllipse(g, br, cx - rad, cy - rad, rad * 2.0f, rad * 2.0f);
    GdipDeleteBrush(br);

    GdipCreatePen1(ACOL(255, RGB(255, 255, 255)), fmaxf(1.0f, 1.5f * v->zoom),
                   UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    GdipDrawLine(g, pen, cx - rad * 0.45f, cy, cx + rad * 0.45f, cy);
    if (n->collapsed)
        GdipDrawLine(g, pen, cx, cy - rad * 0.45f, cx, cy + rad * 0.45f);
    GdipDeletePen(pen);
}

static void drawAddButton(GpGraphics* g, const MmDoc* d, const MmView* v, int i)
{
    const MmNode* n;
    float wcx, wcy, wr, cx, cy, r, q;
    COLORREF col;
    GpPen* pen = NULL;

    if (i < 0 || i >= d->count || !d->nodes[i].used) return;
    if (!mmVisible(d, i)) return;
    n = &d->nodes[i];
    col = mmColorOf(d, i);
    mmAddButton(n, &wcx, &wcy, &wr);

    cx = wcx * v->zoom + v->panX;
    cy = wcy * v->zoom + v->panY + (float)v->top;
    r = fmaxf(6.5f, wr * v->zoom);
    q = r * 0.44f;

    fillRound(g, ACOL(248, RGB(255, 255, 255)), cx - r, cy - r, r * 2.0f, r * 2.0f, r);
    strokeRound(g, ACOL(240, col), fmaxf(1.1f, 1.6f * v->zoom),
                cx - r, cy - r, r * 2.0f, r * 2.0f, r);
    GdipCreatePen1(ACOL(240, col), fmaxf(1.1f, 1.6f * v->zoom), UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    GdipDrawLine(g, pen, cx - q, cy, cx + q, cy);
    GdipDrawLine(g, pen, cx, cy - q, cx, cy + q);
    GdipDeletePen(pen);
}

/* ------------------------------------------------------------------ */
/* 文字                                                                */
/* ------------------------------------------------------------------ */

static void drawNodeTexts(HDC hdc, const MmDoc* d, const MmView* v, int editingNode)
{
    int i;
    SetBkMode(hdc, TRANSPARENT);

    for (i = 0; i < d->count; i++) {
        const MmNode* n = &d->nodes[i];
        float x, y, w, h;
        HFONT f;
        HGDIOBJ old;
        RECT rc;

        if (!n->used || i == editingNode || !mmVisible(d, i)) continue;
        nodeScreenRect(v, n, &x, &y, &w, &h);
        if (x + w < 0 || y + h < 0 || x > (float)v->cw || y > (float)v->ch) continue;

        f = mmGetFont(mmFontSize(n->depth) * v->zoom * g_dpi,
                      n->depth <= 1);
        old = SelectObject(hdc, f);
        SetTextColor(hdc, n->parent < 0 ? RGB(255, 255, 255) : RGB(30, 41, 59));

        rc.left = (LONG)x + 3;
        rc.right = (LONG)(x + w) - 3;
        rc.top = (LONG)y;
        rc.bottom = (LONG)(y + h);
        DrawTextW(hdc, n->text, -1, &rc,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                  DT_END_ELLIPSIS);
        SelectObject(hdc, old);
    }
}

static void textLeft(HDC hdc, HFONT f, COLORREF col, const wchar_t* s, float x,
                     float top, float h)
{
    SIZE sz;
    HGDIOBJ old = SelectObject(hdc, f);
    SetTextColor(hdc, col);
    SetBkMode(hdc, TRANSPARENT);
    GetTextExtentPoint32W(hdc, s, (int)wcslen(s), &sz);
    TextOutW(hdc, (int)x, (int)(top + (h - sz.cy) * 0.5f), s, (int)wcslen(s));
    SelectObject(hdc, old);
}

static void textCenter(HDC hdc, HFONT f, COLORREF col, const wchar_t* s, float cx,
                       float top, float h)
{
    SIZE sz;
    HGDIOBJ old = SelectObject(hdc, f);
    SetTextColor(hdc, col);
    SetBkMode(hdc, TRANSPARENT);
    GetTextExtentPoint32W(hdc, s, (int)wcslen(s), &sz);
    TextOutW(hdc, (int)(cx - sz.cx * 0.5f), (int)(top + (h - sz.cy) * 0.5f),
             s, (int)wcslen(s));
    SelectObject(hdc, old);
}

static void drawHeaderText(HDC hdc, const MmDoc* d, const MmView* v)
{
    float H = (float)mmToolbarHeight();
    float pad = 16.0f * g_dpi;
    float logo = 30.0f * g_dpi;
    float x = pad + logo + 12.0f * g_dpi;
    TbLayout L;
    wchar_t buf[MAX_PATH + 32];
    const wchar_t* name = L"未命名";
    SIZE sz;
    HFONT fTitle, fSub;
    float avail;

    tbLayout(v, &L);
    avail = L.items[0].x - x - 10.0f * g_dpi;
    if (avail < 70.0f * g_dpi) return;

    if (d->path[0]) {
        const wchar_t* p = wcsrchr(d->path, L'\\');
        name = p ? p + 1 : d->path;
    }

    fTitle = mmGetFont(15.0f * g_dpi, 1);
    textLeft(hdc, fTitle, RGB(15, 23, 42), L"思维导图", x, 0, H - 12.0f * g_dpi);
    {
        HGDIOBJ old = SelectObject(hdc, fTitle);
        GetTextExtentPoint32W(hdc, L"思维导图", 4, &sz);
        SelectObject(hdc, old);
    }

    if (avail > 150.0f * g_dpi) {
        float sx = x + sz.cx + 10.0f * g_dpi;
        fSub = mmGetFont(12.5f * g_dpi, 0);
        wsprintfW(buf, L"%s%s", name, d->dirty ? L" *" : L"");
        textLeft(hdc, fSub, RGB(148, 163, 184), buf, sx, 0, H - 12.0f * g_dpi);
    }

    /* 缩放百分比 */
    {
        HFONT fz = mmGetFont(12.5f * g_dpi, 0);
        wsprintfW(buf, L"%d%%", (int)(v->zoom * 100.0f + 0.5f));
        textCenter(hdc, fz, RGB(71, 85, 105), buf,
                   L.zoom.x + L.zoom.w * 0.5f, L.zoom.y, L.zoom.h);
    }

    /* 帮助按钮上的 ? */
    {
        HFONT fh = mmGetFont(14.0f * g_dpi, 1);
        textCenter(hdc, fh, RGB(100, 116, 139), L"?",
                   L.help.x + L.help.w * 0.5f, L.help.y, L.help.h);
    }
}

static const wchar_t* tbHint(int id)
{
    switch (id) {
    case MM_TB_NEW: return L"新建思维导图    Ctrl+N";
    case MM_TB_OPEN: return L"打开文件    Ctrl+O";
    case MM_TB_SAVE: return L"保存    Ctrl+S";
    case MM_TB_UNDO: return L"撤销    Ctrl+Z";
    case MM_TB_REDO: return L"重做    Ctrl+Y";
    case MM_TB_ADD_CHILD: return L"添加子主题    Tab";
    case MM_TB_ADD_SIBLING: return L"添加同级主题    Enter";
    case MM_TB_DELETE: return L"删除主题    Delete";
    case MM_TB_ARRANGE: return L"自动整理布局";
    case MM_TB_FIT: return L"适应窗口    Ctrl+0";
    case MM_TB_ZOOM_OUT: return L"缩小";
    case MM_TB_ZOOM_IN: return L"放大";
    case MM_TB_HELP: return L"快捷键说明";
    default: return NULL;
    }
}

static void drawStatusBar(HDC hdc, const MmDoc* d, const MmView* v, int hot)
{
    int barH = (int)(BAR_H * g_dpi);
    int top = v->ch - barH;
    RECT rc;
    HPEN pen;
    HGDIOBJ oldPen;
    HFONT f, oldFont;
    wchar_t buf[64];
    const wchar_t* hint = tbHint(hot);
    int i, count = 0;

    rc.left = 0; rc.top = top; rc.right = v->cw; rc.bottom = v->ch;
    {
        HBRUSH b = CreateSolidBrush(RGB(252, 253, 255));
        FillRect(hdc, &rc, b);
        DeleteObject(b);
    }

    pen = CreatePen(PS_SOLID, 1, RGB(237, 240, 246));
    oldPen = SelectObject(hdc, pen);
    MoveToEx(hdc, 0, top, NULL);
    LineTo(hdc, v->cw, top);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);

    f = mmGetFont(12.0f * g_dpi, 0);
    oldFont = SelectObject(hdc, f);
    SetBkMode(hdc, TRANSPARENT);

    rc.left = (LONG)(16 * g_dpi);
    rc.right = v->cw - (LONG)(120 * g_dpi);
    rc.top = top;
    rc.bottom = v->ch;
    SetTextColor(hdc, hint ? RGB(79, 70, 229) : RGB(148, 163, 184));
    if (!hint)
        hint = L"Tab/＋ 子主题    Enter 同级    F2 重命名    Delete 删除    "
               L"Space 折叠    拖动节点移动    滚轮缩放";
    DrawTextW(hdc, hint, -1, &rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    for (i = 0; i < d->count; i++)
        if (d->nodes[i].used) count++;
    wsprintfW(buf, L"共 %d 个主题", count);
    SetTextColor(hdc, RGB(148, 163, 184));
    rc.left = v->cw - (LONG)(130 * g_dpi);
    rc.right = v->cw - (LONG)(14 * g_dpi);
    DrawTextW(hdc, buf, -1, &rc,
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
}

/* ------------------------------------------------------------------ */
/* 主绘制                                                              */
/* ------------------------------------------------------------------ */

void mmRender(HDC hdc, const MmDoc* d, const MmView* v, int hover, int editingNode,
              int mouseX, int mouseY, int mouseInside)
{
    GpGraphics* g = NULL;
    int barH = (int)(BAR_H * g_dpi);
    int hot = 0;
    int bgOk = 0;

    if (mouseInside) hot = mmToolbarHit(v, mouseX, mouseY);

    /* 先铺缓存的画布背景，再在其上绘制节点，避免每帧重复绘制渐变与点阵 */
    {
        HDC bg = backdropFor(hdc, v);
        if (bg) {
            BitBlt(hdc, 0, 0, v->cw, v->ch, bg, 0, 0, SRCCOPY);
            bgOk = 1;
        }
    }

    GdipCreateFromHDC(hdc, &g);
    GdipSetSmoothingMode(g, SmoothingModeAntiAlias);
    GdipSetPixelOffsetMode(g, PixelOffsetModeHalf);
    GdipSetCompositingQuality(g, CompositingQualityHighQuality);

    if (!bgOk) drawBackground(g, hdc, v);

    if (d->root >= 0 && d->nodes[d->root].used) {
        int i;
        drawConnectors(g, d, v, d->root);
        for (i = 0; i < d->count; i++)
            if (d->nodes[i].used && mmVisible(d, i)) drawNode(g, d, v, i);
        drawSelection(g, d, v, d->selected, 0);
        if (hover >= 0 && hover < d->count && d->nodes[hover].used &&
            mmVisible(d, hover) && hover != d->selected)
            drawSelection(g, d, v, hover, 1);
        for (i = 0; i < d->count; i++)
            if (d->nodes[i].used && mmVisible(d, i)) drawBadge(g, d, v, i);
        if (hover >= 0 && hover < d->count && d->nodes[hover].used)
            drawAddButton(g, d, v, hover);
        if (d->selected >= 0 && d->selected != hover)
            drawAddButton(g, d, v, d->selected);
    }

    drawToolbar(g, v, hot);

    GdipFlush(g, FlushIntentionSync);
    GdipDeleteGraphics(g);

    /* 节点文字：裁剪到画布区域，避免压到工具栏/状态栏 */
    {
        HRGN rgn = CreateRectRgn(0, v->top, v->cw, v->ch - barH);
        SelectClipRgn(hdc, rgn);
        drawNodeTexts(hdc, d, v, editingNode);

        if (d->root >= 0 && d->nodes[d->root].firstChild < 0 &&
            !d->nodes[d->root].collapsed) {
            RECT rc;
            HFONT f = mmGetFont(13.0f * g_dpi, 0);
            HGDIOBJ old = SelectObject(hdc, f);
            const MmNode* n = &d->nodes[d->root];
            float x, y, w, h;
            nodeScreenRect(v, n, &x, &y, &w, &h);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(148, 163, 184));
            rc.left = (LONG)(x - 200);
            rc.right = (LONG)(x + w + 200);
            rc.top = (LONG)(y + h + 14);
            rc.bottom = rc.top + (LONG)(40 * g_dpi);
            DrawTextW(hdc, L"按 Tab 或点击节点右侧 ＋ 添加子主题", -1, &rc,
                      DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(hdc, old);
        }
        SelectClipRgn(hdc, NULL);
        DeleteObject(rgn);
    }

    drawHeaderText(hdc, d, v);
    drawStatusBar(hdc, d, v, hot);
}
