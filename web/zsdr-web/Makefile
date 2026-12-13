# SPDX-License-Identifier: GPL-3.0-or-later
#
# make            dist/ with the page (modules bundled into one file per entry point) and zsdr_core.wasm (needs clang and wasm-ld: nix-shell shell.nix)
# make native     build/libzsdr_core.so with the host cc, for tests/host/test_zsdr_core.py
# make clean
#
# libvrt (MIT) is compiled from its checkout, not copied and not edited.
# libvrt sits in the west workspace at modules/lib/libvrt: three levels up from zsdr/web/zsdr-web, five from a
# worktree wt/<stream>/zsdr/web/zsdr-web. Override with LIBVRT=... for any other layout.
HERE := $(dir $(lastword $(MAKEFILE_LIST)))
LIBVRT_CANDIDATES := $(abspath $(HERE)../../../modules/lib/libvrt $(HERE)../../../../../modules/lib/libvrt)
LIBVRT ?= $(firstword $(wildcard $(LIBVRT_CANDIDATES)) $(firstword $(LIBVRT_CANDIDATES)))

CLANG ?= clang
CC ?= cc
CORE := core
LIBVRT_SRC := vrt_read vrt_init vrt_util vrt_util_internal vrt_words vrt_fixed_point
CORE_NAMES := rt fft spectrum vrt_in zsdr_core
HEADERS := $(wildcard $(CORE)/*.h)

COMMON_FLAGS := -O2 -fno-strict-aliasing -fvisibility=hidden -I$(CORE) -I$(LIBVRT)/include -I$(LIBVRT)/src
WARN := -Wall -Wextra -Wno-unused-parameter
WASM_CFLAGS := --target=wasm32 -msimd128 -ffreestanding -fno-builtin $(COMMON_FLAGS)
WASM_LDFLAGS := --target=wasm32 -nostdlib -Wl,--no-entry -Wl,--export-dynamic -Wl,-z,stack-size=65536 \
	-Wl,--strip-all

# One object list per target; libvrt is third party code, so it is built without our warnings.
WASM_OBJ := $(addprefix build/wasm/,$(addsuffix .o,$(CORE_NAMES))) \
	$(addprefix build/wasm/vrt_,$(addsuffix .o,$(LIBVRT_SRC)))
NATIVE_OBJ := $(addprefix build/native/,$(addsuffix .o,$(CORE_NAMES))) \
	$(addprefix build/native/vrt_,$(addsuffix .o,$(LIBVRT_SRC)))

WWW_FILES := $(wildcard www/*)

.PHONY: all native clean
all: dist/zsdr_core.wasm dist/index.html

build/wasm/%.o: $(CORE)/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CLANG) $(WASM_CFLAGS) $(WARN) -c $< -o $@

build/wasm/vrt_%.o: $(LIBVRT)/src/%.c
	@mkdir -p $(@D)
	$(CLANG) $(WASM_CFLAGS) -w -c $< -o $@

build/native/%.o: $(CORE)/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) -fPIC $(COMMON_FLAGS) $(WARN) -c $< -o $@

build/native/vrt_%.o: $(LIBVRT)/src/%.c
	@mkdir -p $(@D)
	$(CC) -fPIC $(COMMON_FLAGS) -w -c $< -o $@

dist/zsdr_core.wasm: $(WASM_OBJ)
	@mkdir -p dist
	$(CLANG) $(WASM_LDFLAGS) $^ -o $@

# The page is served by a board with a handful of free TCP connections: the modules of www/ go out as one file per
# entry point (bundle.py), the rest is copied.
ENTRY_POINTS := main.js dsp_worker.js rx_worker.js
STATIC_FILES := $(filter-out %.js,$(WWW_FILES))

dist/index.html: $(WWW_FILES) bundle.py
	@mkdir -p dist
	rm -f dist/*.js
	cp $(STATIC_FILES) dist/
	python3 bundle.py www dist $(ENTRY_POINTS)
	touch $@

native: build/libzsdr_core.so

build/libzsdr_core.so: $(NATIVE_OBJ)
	$(CC) -shared $^ -o $@

clean:
	rm -rf dist build
