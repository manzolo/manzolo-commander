# Shortcuts around Meson. `make help` lists them.
BUILD  ?= build
PREFIX ?= /usr/local

.PHONY: help build test run install uninstall clean

help: ## Show this list
	@grep -E '^[a-z-]+:.*## ' $(MAKEFILE_LIST) | awk -F ':.*## ' '{printf "  make %-10s %s\n", $$1, $$2}'

$(BUILD)/build.ninja:
	meson setup $(BUILD) --prefix=$(PREFIX)

build: $(BUILD)/build.ninja ## Compile into ./build
	meson compile -C $(BUILD)

test: build ## Run the tests
	meson test -C $(BUILD) --print-errorlogs

run: build ## Compile and start the file manager, with the plugins just built
	MANZOLO_COMMANDER_PLUGIN_PATH=$(BUILD)/plugins $(BUILD)/manzolo-commander

install: build ## Install under PREFIX (default /usr/local; may need sudo)
	meson install -C $(BUILD)

uninstall: ## Remove what `make install` installed
	ninja -C $(BUILD) uninstall

clean: ## Delete the build folder
	rm -rf $(BUILD)
