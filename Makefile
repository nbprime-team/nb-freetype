# nb-freetype.nbl -- 独立渲染器：裁剪版 FreeType 2.14 + 抗锯齿字形缓存。
#
# 它是**共享依赖**：nb-markdown（排版）与 nbapp 应用都从这里取 FreeType，
# 仓库里只有这一份 FreeType 源码（freetype/ 目录，UPSTREAM.md 记来源）。
#
# 产物是可运行时装载的模块（NBL2 容器）：
#   make            -> build/nb-freetype.nbl
#   make hosttest   -> 主机侧自检（不需要计算器）
#
# ENTRIES 的顺序就是 ABI：nblpack 把它写成模块头里的偏移表，调用方按序号取。
MODULE  := nb-freetype
ENTRIES := nbfreetype_version nbfreetype_bind nbfreetype_open \
           nbfreetype_measure nbfreetype_draw nbfreetype_stats \
           nbfreetype_close nbfreetype_metrics nbfreetype_open_file nbfreetype_last_ft_error
SRCS    := src/nbfreetype.c src/nbshim.c nbsetjmp.S


# 只编 glyf 基础 TrueType 需要的那几个子系统；cff/psaux/pshinter/psnames
# 在 640 KB 的 arena 里是约 100 KB 的死重量（字体面都是 TrueType）。
FT_SRCS := base/ftdebug base/ftinit base/ftbase base/ftbitmap base/ftmm \
           sfnt/sfnt truetype/truetype smooth/smooth autofit/autofit

# 流支持**打开**：Regular 面 4.6 MB，整块读进内存会把可用内存吃掉一大半，
# 也会让启动/退出变慢。用 FT_Stream 按需读文件（宿主的 open/read/seek 回调）。
FT_INC_FIRST := -Icalc -Iinclude -Ifreetype/nmarkdown

FT ?= freetype
SDK ?= ../toolchain

# FreeType 的公共头与我们的头都要在路径里
CFLAGS += -Iinclude -Ifreetype/include

# 源文件在 src/ 下，通用编译规则不会为子目录建目录
$(shell mkdir -p build/src)

include ../toolchain/templates/module.mk

hosttest: src/nbfreetype.c
	@echo "host test needs the SDK shim; run: make -C . hosttest"
