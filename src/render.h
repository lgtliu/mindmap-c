/*
 * render.h - 绘制层接口（GDI+ / GDI）
 */
#ifndef RENDER_H
#define RENDER_H

#include "mindmap.h"

/* 工具栏按钮标识 */
enum {
    MM_TB_NONE = 0,
    MM_TB_NEW,
    MM_TB_OPEN,
    MM_TB_SAVE,
    MM_TB_UNDO,
    MM_TB_REDO,
    MM_TB_ADD_CHILD,
    MM_TB_ADD_SIBLING,
    MM_TB_DELETE,
    MM_TB_ARRANGE,
    MM_TB_FIT,
    MM_TB_ZOOM_OUT,
    MM_TB_ZOOM_IN,
    MM_TB_HELP
};

void mmRenderInit(void);
void mmRenderShutdown(void);
void mmSetDpi(float dpi);
int  mmToolbarHeight(void);
int  mmToolbarHit(const MmView* v, int mx, int my);

void mmRender(HDC hdc, const MmDoc* d, const MmView* v, int hover, int editingNode,
              int mouseX, int mouseY, int mouseInside);

#endif /* RENDER_H */
