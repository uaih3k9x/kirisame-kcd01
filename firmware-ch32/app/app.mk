# 由上级 Makefile 包含，路径相对 firmware-ch32/。
.DEFAULT_GOAL := all
APP_SRCS := $(addprefix app/,main.c app.c proto.c input.c text.c view.c glyphs.c)
.PHONY: test-app-host
test: test-app-host
test-app-host:
	$(MAKE) -C app/tests
