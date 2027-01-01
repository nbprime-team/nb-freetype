# nb-freetype —— 独立渲染器（FreeType 2.14 裁剪版）

> ⚠️ **AI 生成 / 辅助创作：DeepSeek V4.1 Flash（已人工审查）**

以 NBL2 模块装载（不链进应用），字体面由调用方提供——例如固件自带的
`A:\programs\misc\armfir.dat` 或任意 TrueType 文件。**不随应用分发字体数据**。
仓库里只有这一份 FreeType 源码（`freetype/`，来源见 `freetype/UPSTREAM.md`）。

## 产物

```bash
make            # -> build/nb-freetype.nbl（NBL2，ABI 1.0，10 个入口，175,236 B）
```

装载时重定位 `R_ARM_ABS32`；模块自己不做文件 I/O、不向固件申请内存，全部走宿主回调
（分配器 + 预算 + 文件）。

## API（`include/nbfreetype.h`，顺序即 ABI）

| # | 入口 | 作用 |
|---|---|---|
| 0 | `nbfreetype_version` | 版本 |
| 1 | `nbfreetype_bind` | 绑定宿主分配器 + 内存预算 |
| 2 | `nbfreetype_open` | 从内存里的字体面开一个字号 |
| 3 | `nbfreetype_measure` | UTF-8 串宽 |
| 4 | `nbfreetype_draw` | 抗锯齿混合进 32bpp 表面 |
| 5 | `nbfreetype_stats` | 字形缓存用量 / 峰值 |
| 6 | `nbfreetype_close` | 关句柄 |
| 7 | `nbfreetype_metrics` | 上/下伸与行高 |
| 8 | `nbfreetype_open_file` | 按需从文件读字体面（只读需要的表） |
| 9 | `nbfreetype_last_ft_error` | 最近一次 FreeType 错误 |

入口表与 `toolchain/abi/nb-freetype.json` 一致；应用经装载器/版本化头调用
（见 `toolchain/GUIDE.md`）。

## 用法

`nbfreetype_bind(&mem, budget)` 传入分配器（nbapp 里是 arena）；`open` 接收整块字体
字节，`open_file(path, off, len, px, &err)` 通过宿主 `open/read/seek/close` 按需读取
（4.6 MB 的 Regular 面只占约 400 KB RAM）。最小可执行演示：

```bash
make -C demo   # -> demo/build/nbfreetype.hpappdir/（nb-freetype.nbl 随目录一起）
```

## 依赖方

| 依赖方 | 用途 |
|---|---|
| `nb-markdown` | 排版用的 FreeType 来源 |
| `nbfont` | TTF 后端 |
| `nb-package-index/src/apps/` | `nbhello`、`nbdash`、`nbstress` 等示例/压力测试 |

## 裁剪

只编 `base/sfnt/truetype/smooth/autofit`（外加 ftdebug/ftinit/ftbitmap/ftmm）；
CFF/Type1/pshinter/psnames 不编（字体面是 glyf 型 TrueType）。模块清单在
`calc/nbfreetype_ftmodule.h`，需要新的字体格式时在那里加模块、Makefile 加源文件。

## 许可

仓库级 `LICENSE` 是 MIT。`freetype/` 是上游 FreeType 2.14 源码，按 `freetype/LICENSE.TXT`
的 **FTL 或 GPLv2** 二选一分发。
