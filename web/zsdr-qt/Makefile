# SPDX-License-Identifier: GPL-3.0-or-later
#
# make            dist/ with the Qt app, the page and the workers (needs nix-shell web/zsdr-qt/shell.nix)
# make clean
#
# The workers and zsdr_core.wasm are built by web/zsdr-web/Makefile and copied from its dist/, not duplicated.
WEB := ../zsdr-web
QT_CMAKE ?= qt-cmake
BUILD := build
QT_FILES := zsdr_qt.js zsdr_qt.wasm qtloader.js
WEB_FILES := zsdr_core.wasm dsp_worker.js rx_worker.js
# Plain modules of web/zsdr-web/www that loader.js imports; they are not in its dist (main.js bundles them).
WEB_MODULES := gpu_check.js
SOURCES := CMakeLists.txt $(wildcard src/* qml/* shaders/*)

.PHONY: all clean web
all: dist/index.html

web:
	$(MAKE) -C $(WEB) all

# The QML files are inputs too: the import scan (the plugins linked into the wasm) runs in the configure step.
$(BUILD)/build.ninja: CMakeLists.txt $(wildcard qml/*.qml)
	$(QT_CMAKE) -S . -B $(BUILD) -G Ninja

$(BUILD)/zsdr_qt.wasm: $(BUILD)/build.ninja $(SOURCES)
	cmake --build $(BUILD)

# index.html is the stamp: it is rewritten whenever any input is newer.
dist/index.html: $(BUILD)/zsdr_qt.wasm www/index.html www/loader.js $(addprefix $(WEB)/www/,$(WEB_MODULES)) web
	mkdir -p dist
	cd $(BUILD) && cp -f $(QT_FILES) ../dist/
	cp www/index.html www/loader.js dist/
	cd $(WEB)/dist && cp $(WEB_FILES) $(CURDIR)/dist/
	cd $(WEB)/www && cp $(WEB_MODULES) $(CURDIR)/dist/
	touch $@

clean:
	rm -rf dist $(BUILD)
