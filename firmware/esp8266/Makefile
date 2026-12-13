# Sonoff 4CH R2 (ESP8285, 1 MB) firmware. Arduino ESP8266 core 3.1.2 + makeEspArduino.
#
#   make tools        # once: fetch core, toolchain, makeEspArduino, cJSON into .deps/
#   make              # build/evapo.bin(.gz) and build/evapo-minimal.bin(.gz)
#   make flash PORT=/dev/ttyUSB0       # serial flash (full image, erases nothing else)
#   make sizes        # image sizes against the flash budget

DEPS      := $(CURDIR)/.deps
# realpath resolves local symlinks; falls back to the plain path before `make tools`.
rp         = $(or $(realpath $(1)),$(1))
ESP_ROOT  := $(call rp,$(DEPS)/esp8266)
MKESP     := $(call rp,$(DEPS)/makeEspArduino)/makeEspArduino.mk
CJSON     := $(call rp,$(DEPS)/cJSON)
OUT       := $(CURDIR)/build
WEBUI_GZ  := $(CURDIR)/../../webui/dist/index.html.gz
WEBUI_ICON := $(CURDIR)/../../webui/assets/apple-touch-icon.png
CORE_VER  := 3.1.2
PORT      ?= /dev/ttyUSB0

# ESP8285, DOUT flash, 1 MB with 64 KB LittleFS (sketch area 0x0-0xEB000)
COMMON := ESP_ROOT=$(ESP_ROOT) BOARD=esp8285 FLASH_DEF=1M64 FLASH_MODE=dout \
          BUILD_ROOT=$(OUT)/obj UPLOAD_PORT=$(PORT)
# Shared engine (core/) and cJSON are compiled into the image.
FW_LIBS  := $(abspath $(CURDIR)/../../core/src) $(CJSON)/cJSON.c
FW_FLAGS := -I$(CURDIR)/../../core/include -I$(CJSON) \
            -DIRR_MAX_ZONES=4 -DIRR_MAX_PROGRAMS=8 -DIRR_MAX_STEPS=16 -DIRR_MAX_SLOTS=64

.PHONY: all tools full minimal flash flash-minimal sizes clean

all: full minimal sizes

tools:
	@mkdir -p $(DEPS)
	@test -d $(ESP_ROOT) || git clone --depth 1 -b $(CORE_VER) https://github.com/esp8266/Arduino $(ESP_ROOT)
	@cd $(ESP_ROOT) && git submodule update --init --depth 1 && cd tools && python3 get.py
	@test -d $(DEPS)/makeEspArduino || git clone --depth 1 https://github.com/plerup/makeEspArduino $(DEPS)/makeEspArduino
	@test -d $(CJSON) || git clone --depth 1 -b v1.7.18 https://github.com/DaveGamble/cJSON $(CJSON)

irrigation/www.h: tools/embed.py $(wildcard $(WEBUI_GZ)) $(WEBUI_ICON)
	python3 tools/embed.py $(WEBUI_GZ) $@ $(WEBUI_ICON)

full: irrigation/www.h
	$(MAKE) -f $(MKESP) $(COMMON) SKETCH=$(CURDIR)/irrigation/irrigation.ino \
	    EXPAND_LIBS=1 LIBS='$(FW_LIBS)' BUILD_EXTRA_FLAGS='$(FW_FLAGS)' all
	@cp $(OUT)/obj/irrigation_esp8285/irrigation.bin $(OUT)/evapo.bin
	@gzip -9 -n -k -f $(OUT)/evapo.bin

minimal:
	$(MAKE) -f $(MKESP) $(COMMON) SKETCH=$(CURDIR)/minimal/minimal.ino all
	@cp $(OUT)/obj/minimal_esp8285/minimal.bin $(OUT)/evapo-minimal.bin
	@gzip -9 -n -k -f $(OUT)/evapo-minimal.bin

flash: full
	$(MAKE) -f $(MKESP) $(COMMON) SKETCH=$(CURDIR)/irrigation/irrigation.ino EXPAND_LIBS=1 LIBS='$(FW_LIBS)' BUILD_EXTRA_FLAGS='$(FW_FLAGS)' flash

sizes:
	@python3 tools/sizes.py $(OUT)/evapo.bin $(OUT)/evapo-minimal.bin

clean:
	rm -rf $(OUT) irrigation/www.h
