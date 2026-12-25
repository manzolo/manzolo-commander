# Shortcuts around Meson. `make help` lists them.
BUILD  ?= build
PREFIX ?= /usr/local

.PHONY: help build test run tui install uninstall clean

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

tui: build ## Compile and start the one for the terminal (mcommander)
	$(BUILD)/mcommander

install: build ## Install under PREFIX (default /usr/local; may need sudo)
	meson install -C $(BUILD)

uninstall: ## Remove what `make install` installed
	ninja -C $(BUILD) uninstall

deb: ## Build the Debian package in a clean Debian 13 container (dist/)
	packaging/build-deb.sh

deb-check: ## Install the newest package of dist/ in clean containers and start it
	packaging/check-deb.sh "$$(ls -t dist/*.deb | head -n 1)" debian:13
	packaging/check-deb.sh "$$(ls -t dist/*.deb | head -n 1)" ubuntu:26.04

clean: ## Delete the build folder
	rm -rf $(BUILD)
