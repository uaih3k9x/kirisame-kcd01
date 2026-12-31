# 主机测试。目标机构建由上级目录的公共构建文件负责。
CC ?= cc
OUT ?= build
BRIDGE = ../../../host/bridge.py
WARN = -std=c11 -Wall -Wextra -Werror
SAN = -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all
INC = -I.. -I. -I../../bsp
CORE = ../proto.c ../input.c ../text.c ../view.c ../glyphs.c
HDR = $(wildcard ../*.h ../../bsp/bsp.h *.h)
.PHONY: test preview clean
test: $(OUT)/proto $(OUT)/app $(OUT)/libpanel.so
	$(OUT)/proto
	$(OUT)/app
	PANEL_LIB=$(OUT)/libpanel.so python3 -B test_bridge_compat.py
$(OUT):
	mkdir -p $@
$(OUT)/proto: test_proto.c old.c $(CORE) $(HDR) | $(OUT)
	$(CC) $(WARN) $(EXTRA) $(SAN) $(INC) -c old.c -o $(OUT)/old.o
	$(CC) $(WARN) $(EXTRA) $(SAN) $(INC) test_proto.c $(CORE) $(OUT)/old.o -o $@
$(OUT)/app: test_app.c fake_bsp.c ../app.c $(CORE) $(HDR) | $(OUT)
	$(CC) $(WARN) $(EXTRA) $(SAN) $(INC) test_app.c fake_bsp.c ../app.c $(CORE) -o $@
$(OUT)/libpanel.so: probe.c ../proto.c $(HDR) | $(OUT)
	$(CC) $(WARN) -O1 -fPIC -shared $(INC) probe.c ../proto.c -o $@
# 用真实的 app.c 渲染画面图
preview: $(OUT)/preview
	$(OUT)/preview | python3 -B preview.py ../preview
$(OUT)/preview: preview.c fake_bsp.c ../app.c $(CORE) $(HDR) | $(OUT)
	$(CC) $(WARN) $(SAN) $(INC) preview.c fake_bsp.c ../app.c $(CORE) -o $@
clean:
	rm -rf $(OUT)
