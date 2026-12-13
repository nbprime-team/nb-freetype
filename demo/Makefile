# nb-freetype 的最小可执行演示（真机上验证渲染器）
#   make          -> build/nbfreetype.hpappdir/
#   把整个目录拷到 C:\DATA\ 即可（模块 nb-freetype.nbl 会一起进去）
APP     := nbfreetype
ARENA   := 458752
LOG     := 0          # 1 会从原生应用里写文件：真机上可能阻塞，默认关
SDK     ?= ../../toolchain
MODULES := ../build/nb-freetype.nbl
EXTRA_CFLAGS := -I../include
include $(SDK)/templates/nbapp.mk
