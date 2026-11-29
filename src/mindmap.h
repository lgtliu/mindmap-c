/*
 * mindmap.h - 思维导图核心模型（纯 C / Win32）
 * 节点树、自动布局、序列化、撤销历史。
 */
#ifndef MINDMAP_H
#define MINDMAP_H

#include <windows.h>

#define MM_MAX_TEXT   256
#define MM_MAX_NODES  2048
#define MM_PALETTE    8

typedef struct MmNode {
    int   used;
    int   parent;
    int   firstChild, lastChild;
    int   prevSibling, nextSibling;
    int   nextFree;
    int   depth;
    int   collapsed;
    int   color;          /* 分支配色索引，根节点为 -1 */
    float ox, oy;         /* 相对自动布局的手动偏移 */
    float x, y, w, h;     /* 布局计算结果（世界坐标） */
    wchar_t text[MM_MAX_TEXT];
} MmNode;

typedef struct MmDoc {
    MmNode nodes[MM_MAX_NODES];
    int    count;
    int    freeList;
    int    root;
    int    selected;
    int    dirty;
    wchar_t path[MAX_PATH];
} MmDoc;

typedef struct MmView {
    float zoom;
    float panX, panY;
    int   cw, ch;
    int   top;            /* 画布顶部留给工具栏的高度 */
} MmView;

/* 文本测量回调，由界面层提供（返回未缩放的世界像素尺寸） */
typedef void (*MmMeasureFn)(const wchar_t* text, int depth, float* w, float* h);

void     mmSetMeasure(MmMeasureFn fn);

void     mmInitDoc(MmDoc* d);
int      mmAddNode(MmDoc* d, int parent, const wchar_t* text);
void     mmDeleteNode(MmDoc* d, int idx);
void     mmSetText(MmDoc* d, int idx, const wchar_t* text);
int      mmHasChildren(const MmDoc* d, int idx);
int      mmVisible(const MmDoc* d, int idx);
void     mmTranslateSubtree(MmDoc* d, int idx, float dx, float dy);

void     mmLayout(MmDoc* d);
void     mmFitView(const MmDoc* d, MmView* v, int bottomBar);
int      mmHitTest(const MmDoc* d, float wx, float wy);
/* 节点右侧“＋”按钮的圆形区域（世界坐标），用于绘制与鼠标命中 */
void     mmAddButton(const MmNode* n, float* cx, float* cy, float* r);

COLORREF mmColorOf(const MmDoc* d, int idx);
float    mmFontSize(int depth);
float    mmNodeRadius(const MmNode* n);
float    mmTextPadX(const MmNode* n);
float    mmTextPadY(const MmNode* n);

int      mmSerialize(const MmDoc* d, wchar_t** out);
int      mmDeserialize(MmDoc* d, const wchar_t* text);
int      mmSaveDoc(MmDoc* d, const wchar_t* path);
int      mmLoadDoc(MmDoc* d, const wchar_t* path);

typedef struct MmHistory {
    wchar_t** items;
    int       count, cap;
    wchar_t** redo;
    int       rcount, rcap;
} MmHistory;

void mmHistInit(MmHistory* h);
void mmHistFree(MmHistory* h);
void mmHistBeforeChange(MmHistory* h, const MmDoc* d);
int  mmHistUndo(MmHistory* h, MmDoc* d);
int  mmHistRedo(MmHistory* h, MmDoc* d);
void mmHistClear(MmHistory* h);

#endif /* MINDMAP_H */
