# Standalone build of the MQTT Irrigation Control4 driver.
# Layout mirrors github.com/krishy2/control4-mqtt so the driver can move back
# into that repo unchanged (see README.md).

DRIVER  := cp_mqtt_irrigation
LUAPATH := $(CURDIR)/test/?.lua;$(CURDIR)/src/?.lua;$(CURDIR)/src/?/init.lua;$(CURDIR)/vendor/?.lua;$(CURDIR)/vendor/?/init.lua;;

.PHONY: test build smoke clean
test: ## Run the Lua tests (needs luajit)
	@for f in test/test_*.lua; do echo "==> $$f"; LUA_PATH="$(LUAPATH)" luajit -e "require('c4_shim')" $$f || exit 1; done

build: test ## Build dist/$(DRIVER).c4z
	python3 tools/bundle.py $(DRIVER) $(VERSION)
	$(MAKE) --no-print-directory smoke

smoke: ## Load the bundled driver.lua under the C4 shim
	@rm -rf dist/smoke && mkdir -p dist/smoke && cd dist/smoke && unzip -q ../$(DRIVER).c4z
	@LUA_PATH="$(CURDIR)/test/?.lua;;" luajit tools/smoke.lua dist/smoke

clean:
	rm -rf dist
