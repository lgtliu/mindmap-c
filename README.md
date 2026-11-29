# 思维导图 MindMap

一款用纯 C 语言 + Win32/GDI+ 编写的轻量级桌面思维导图软件，无需运行时依赖，编译后即为单个可执行文件。

## 功能

- 中心主题 + 无限层级分支，自动横向布局
- 悬停节点显示「＋」按钮，一键添加子主题
- 双击或 F2 重命名，Tab 加子主题，Enter 加同级，Delete 删除
- 拖动节点手动微调位置，空格折叠/展开分支
- 滚轮缩放、空白处拖动平移、适应窗口
- 撤销/重做（Ctrl+Z / Ctrl+Y）
- `.mmap` 文件保存与读取（UTF-8）

## 构建

需要 GCC（MinGW-w64，支持 gnu99）：

```bat
build.bat
```

生成 `bin\MindMap.exe`。调试版：

```bat
build.bat debug
```

## 目录结构

```
src/mindmap.h   数据模型与布局接口
src/mindmap.c   节点树、自动布局、序列化、撤销历史
src/render.h    绘制层与工具栏接口
src/render.c    GDI+ 工具栏、节点卡片、连线、状态栏
src/main.c      Win32 窗口、消息循环、交互与文件操作
build.bat       构建脚本
```

## 许可证

本项目采用 **[PolyForm Noncommercial License 1.0.0](LICENSE)** 授权：

**仅允许非商业用途，禁止任何商业使用**（包括但不限于销售、付费服务、商业产品集成等）。
个人学习、研究、教学及非营利组织使用不受限制。如需商业授权，请联系作者。
