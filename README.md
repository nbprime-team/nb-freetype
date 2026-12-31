# nb-freetype —— 独立渲染器（FreeType 2.14 裁剪版）

> ⚠️ **DeepSeek V4.1 Flash AI 生成 / 辅助创作（已人工审查，待重写）**

**这是仓库里唯一的一份 FreeType 源码**（`freetype/`，来源见 `freetype/UPSTREAM.md`）。
`nb-markdown`（排版）与 nbapp 应用都从这里取 FreeType——`nb-markdown/Makefile.prime`
直接引用 `../nb-freetype/freetype`，不再自带副本。

**从这里开始**：`make` 出模块 → 看「API」入口表 → 跑「最小可执行演示」；
裁剪范围见「裁剪」，未完成项在文末，许可见最后一节。

## 产物

`make` → `build/nb-freetype.nbl`（NBL2 容器，**174,000 B**：171,136 B 镜像 +
2,864 B 头/重定位表；3,700 B `.bss`；8 个入口；701 个 `R_ARM_ABS32` 在装载时重定位）

它**不链进应用**：应用运行时 `nb_lib_open("nb-freetype.nbl")`，按序号取入口。

## API（`include/nbfreetype.h`，顺序即 ABI）

| # | 入口 | 作用 |
|---|---|---|
| 0 | `nbfreetype_version` | 版本 |
| 1 | `nbfreetype_bind` | 绑定宿主分配器 + 内存预算 |
| 2 | `nbfreetype_open` | 从内存里的字体面开一个字号 |
| 3 | `nbfreetype_measure` | UTF-8 串宽 |
| 4 | `nbfreetype_draw` | 抗锯齿混合进 32bpp 表面 |
| 5 | `nbfreetype_stats` | 字形缓存用量/峰值 |
| 6 | `nbfreetype_close` | 关句柄 |
| 7 | `nbfreetype_metrics` | 上/下伸与行高 |

## 最小可执行演示

```bash
nb build nbfreetype             # -> demo/build/nbfreetype.hpappdir/
```
整个目录拷到 `C:\DATA\` 即可（`nb-freetype.nbl` 会一起进去）。模拟器已验证：
画面 937 种颜色（抗锯齿字形），应用自己退出。

## 依赖方

| 依赖方 | 用途 |
|---|---|
| `nb-markdown` | 排版用的 FreeType 来源 |
| `nb-package-index/library-demos/nbhello` | 单模块最小用法 |
| `nb-package-index/library-demos/nbdash` | 与 `nbui` 双模块同屏 |
| `nb-package-index/tests/nbstress` | 30 项稳定性用例 |

## 稳定性

`nbstress` 在模拟器上：**`RESULT pass 30 fail 0`**（heap high-water 25,942 B）。
覆盖：缺字体、截断面、垃圾字节、极小预算、空串、3000 字行、CJK 落在拉丁面上、
畸形 UTF-8、20 轮开关零泄漏、3 轮模块装卸后 arena 回到起点。

## 裁剪

只编 `base/sfnt/truetype/smooth/autofit`（外加 ftdebug/ftinit/ftbitmap/ftmm）；
CFF/Type1/pshinter/psnames 不编（字体面全是 glyf 型 TrueType，那些在 640 KB arena 里
是约 100 KB 死重量）。模块清单在 `calc/nbfreetype_ftmodule.h`——将来要 CFF，
那里加一行、Makefile 加一个源文件即可。

## 未完成：按需读取字体面（FT_Stream）

已实现：`nbfreetype_open_file(path, off, len, px, &err)` —— 宿主在
`nbfreetype_mem` 里给出 `open/read/seek/close`（就是 nb_open/nb_read/nb_seek/nb_close），
模块把它们包成 `FT_StreamRec`，用 `FT_OPEN_STREAM` 打开，FreeType 只读需要的表。
模块因此从 174,000 B 变成 **175,176 B**（多了 `FT_Stream` 与 `FT_Stream_Open` 桩）。

**当前状态：调用返回 `E_FACE`（err=5）**，即 `FT_Open_Face` 拒绝了这条流。
已排除/已修：`stream->memory` 指向 `&S.memrec`（FT_Stream 自己要分配读缓冲）、
`FT_Stream_Open` 在被裁剪的 ftstream.c 里不存在（补了返回
`FT_Err_Unimplemented_Feature` 的桩）。
下一步排查方向：`fs_read()` 的返回值语义（FreeType 要"未读字节数"）、
`FT_StreamRec.size/base` 的取值、以及 `S.memrec` 在 `FT_Open_Face` 期间是否可用。

在它修好之前，阅读器不要用 4.6 MB 的 Regular 面：整块读进内存会让真机退出后
只剩约 8 MB 可用。

## 按需渲染（FT_Stream）——已跑通

借鉴 PrimeONS 的做法：**只把文件路径交给渲染器，字节由引擎按需读**，
绝不把整块字体面留在 RAM。

```c
nbfreetype_mem mem = { app_alloc, app_free, nb_open, nb_read, nb_seek, nb_close };
nbfreetype_bind(&mem, budget);
void *h = nbfreetype_open_file("A:\\programs\\misc\\armfir.dat",
                               0x40B140u /* Regular */, 4613520u, 16, &err);
```

模块把宿主回调包成 `FT_StreamRec`，用 `FT_OPEN_STREAM` 打开，FreeType 只读它需要的表。

### 关键坑（花了几轮才找到）

`FT_Stream_IoFunc` 的返回值在这个版本里是 **实际读到的字节数**，不是"未读字节数"：

```c
/* freetype/src/base/ftstream.c */
read_bytes = stream->read( stream, pos, buffer, count );
...
if ( read_bytes < count ) { ... Invalid_Stream_Operation }
```

我按常见文档写成"返回未读字节数"（成功返回 0），等于告诉 FreeType 一个字节都没读到，
于是 sfnt 驱动报 `Unknown_File_Format`。改成返回 `got` 即通。

诊断方法（值得记住）：同一份字节走两条路 —— `FT_New_Memory_Face` 与自建流；
内存面 `err=0`、流面 `err=2` 就把故障锁在"流的接线"上，而不是文件或数据。

### 实测（模拟器）

| 指标 | 数值 |
|---|---|
| 字体面 | **PrimeSansFull（Regular），4,613,520 B** |
| 模块内存 used / peak | **225,874 / 226,684 B**（loca + hmtx + 字形缓存） |
| arena 总计 | **402,032 B**（模块映像 175 KB + 工作集 226 KB） |
| 对照：整块载入 | 需 4.6 MB + 6 MB arena（不可行） |

即：**4.6 MB 的 Regular 面，只花 ~400 KB RAM**。

## 许可

仓库级 `LICENSE` 是 MIT（`Copyright (c) 2026 Nbprime`）。`freetype/` 是上游
FreeType 2.14 源码（来源见 `freetype/UPSTREAM.md`），按 `freetype/LICENSE.TXT`
的 **FTL（FreeType License）或 GPLv2** 二选一分发。
