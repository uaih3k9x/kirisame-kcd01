# KCD-01 W1 固件。常用：make test、make bringup、make app、make size
# 正式固件由 app/app.mk 提供 APP_SRCS 和 APP_TEST_SRCS（路径相对本目录）。
TC_DIR  := $(firstword $(wildcard .toolchain/xpack-riscv-none-elf-gcc-*/bin))
CROSS   ?= $(if $(TC_DIR),$(TC_DIR)/)riscv-none-elf-
PY      ?= python3
WARN    := -Wall -Wextra -Wshadow -Wundef -Wstrict-prototypes -Wmissing-declarations -Wvla -Werror
ARCH    := -march=rv32imac_zicsr_zifencei -mabi=ilp32 -msmall-data-limit=8
CFLAGS  := -std=gnu11 $(ARCH) -Os -g -ffreestanding -fno-common -ffunction-sections -fdata-sections \
           $(WARN) -Ibsp -isystem vendor/wch
LDFLAGS := $(ARCH) -nostartfiles -Tbsp/ch32v305.ld -Wl,--gc-sections,--fatal-warnings,--print-memory-usage \
           --specs=nano.specs
HOSTCC  ?= cc
HOSTFLAGS := -std=gnu11 -g -fsanitize=address,undefined $(WARN) -Ibsp -Ibringup -Iapp -Itests

BSP_SRCS := bsp/startup.S bsp/bsp_core.c bsp/bsp_panel.c bsp/bsp_usb.c bsp/bsp_sdi.c bsp/logic.c bsp/usb_core.c
BRINGUP_SRCS := bringup/main.c bringup/runner.c bringup/console.c bringup/pattern.c bringup/auth.c
-include app/app.mk

.PHONY: all bringup app test test-bsp test-app size clean
all: test bringup $(if $(APP_SRCS),app)
bringup: build/bringup.bin
app: build/app.bin
	@:

# 体检固件 HCLK 48 MHz，正式固件 96 MHz；两者的 bsp 分开编译。
build/bringup/%: CFLAGS += -DBSP_HCLK_DIV=2 -Ibringup
build/app/%: CFLAGS += -DBSP_HCLK_DIV=1 -Iapp $(APP_CFLAGS)
objs = $(addprefix build/$(1)/,$(addsuffix .o,$(BSP_SRCS) $(2)))
OBJS_BRINGUP := $(call objs,bringup,$(BRINGUP_SRCS))
OBJS_APP := $(call objs,app,$(APP_SRCS))

define compile_rules
build/$(1)/%.c.o: %.c Makefile
	@mkdir -p $$(@D)
	$$(CROSS)gcc $$(CFLAGS) -MMD -MP -c $$< -o $$@
build/$(1)/%.S.o: %.S Makefile
	@mkdir -p $$(@D)
	$$(CROSS)gcc $$(CFLAGS) -c $$< -o $$@
endef
$(eval $(call compile_rules,bringup))
$(eval $(call compile_rules,app))

build/bringup.elf: $(OBJS_BRINGUP) bsp/ch32v305.ld
	$(CROSS)gcc $(LDFLAGS) -Wl,-Map,$(@:.elf=.map) $(OBJS_BRINGUP) -o $@
build/app.elf: $(OBJS_APP) bsp/ch32v305.ld
	$(CROSS)gcc $(LDFLAGS) -Wl,-Map,$(@:.elf=.map) $(OBJS_APP) -o $@
build/%.bin: build/%.elf
	$(CROSS)objcopy -O binary $< $@
	$(CROSS)size $<

test: test-bsp $(if $(APP_TEST_SRCS),test-app)
test-bsp:
	@mkdir -p build/host
	$(HOSTCC) $(HOSTFLAGS) tests/test_bsp.c bsp/logic.c bsp/usb_core.c -o build/host/test_bsp
	./build/host/test_bsp
	$(HOSTCC) $(HOSTFLAGS) -isystem vendor/wch tests/test_usb_driver.c bsp/logic.c bsp/usb_core.c -o build/host/test_usb
	./build/host/test_usb
	$(HOSTCC) $(HOSTFLAGS) -Wno-missing-declarations -isystem vendor/wch tests/test_core.c bsp/logic.c -o build/host/test_core
	./build/host/test_core
	$(HOSTCC) $(HOSTFLAGS) tests/test_bringup.c bringup/runner.c bringup/console.c bringup/pattern.c bringup/auth.c -o build/host/test_bringup
	./build/host/test_bringup build/host/ram.bin
	KCD_RAM_SAMPLE=build/host/ram.bin $(PY) -B tests/test_kcdcheck.py
test-app:
	@mkdir -p build/host
	$(HOSTCC) $(HOSTFLAGS) $(APP_TEST_SRCS) -o build/host/test_app
	./build/host/test_app

size: build/bringup.elf $(if $(APP_SRCS),build/app.elf)
	$(CROSS)size $^
clean:
	rm -rf build
-include $(OBJS_BRINGUP:.o=.d) $(OBJS_APP:.o=.d)
