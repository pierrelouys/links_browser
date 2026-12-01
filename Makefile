# Standalone Links2 homebrew build for current PSPSDK / PSPDEV.
# TLS uses the bundled wolfSSL 5.9.4-stable source archive under third_party/.
# The build is offline: no downloads, Git clones, submodules or external fetches.
# No PSPRadio, SDL, POSIX-pthread or pspkit entropy/sweep objects are linked.

# Use every online CPU by default; an explicit command-line -j value may override.
NPROC := $(shell nproc)
MAKEFLAGS += -j$(NPROC)

TARGET = Links2
EXTRA_TARGETS = EBOOT.PBP
BUILD_PRX = 1
PSP_EBOOT_TITLE = Links2 PSP
PSP_EBOOT_ICON = ICON0.PNG
# Request the extended user-memory partition (PARAM.SFO MEMSIZE=1) so PSP-2000
# and later get their extra RAM; the runtime heap adapts to whatever is free.
PSP_LARGE_MEMORY = 1

PSPSDK = $(shell psp-config --pspsdk-path)

INCDIR = third_party/kirk-rng third_party/build/wolfssl/include src src/psp src/psp/danzeff src/psp/screen src/psp/vram
KIRK_DIR = third_party/kirk-rng
KIRK_BUILD = $(KIRK_DIR)/build
TLS_VERSION = 5.9.4-stable
TLS_BUILD = third_party/build/wolfssl

CFLAGS = -O2 -G0 -Wall -DPSP -DHAVE_CONFIG_H -DDANZEFF_SCEGU -DHAVE_SSL
# Separate code/data sections so the linker can discard unreachable pieces.
CFLAGS += -ffunction-sections -fdata-sections

# `make DIAG_VERBOSE=1` keeps the high-frequency diagnostic tags (per-input
# sample, per-poll, slow-callback records) in links2.log.
DIAG_VERBOSE ?= 0
CFLAGS += -DLINKS_DIAG_VERBOSE=$(DIAG_VERBOSE)

# `make PERF=0` compiles out the busy/idle instrumentation (src/psp_perf.c).
PERF ?= 1
CFLAGS += -DLINKS_PERF=$(PERF)
CXXFLAGS = -std=gnu++11 -fno-exceptions -fno-rtti

LINKS_OBJS = \
 src/af_unix.o src/auth.o src/beos.o src/bfu.o src/block.o src/bookmarks.o src/builtin.o src/cache.o \
 src/charsets.o src/connect.o src/context.o src/cookies.o src/default.o src/dip.o src/directfb.o \
 src/dither.o src/dns.o src/drivers.o src/error.o src/file.o src/finger.o src/font_include.o \
 src/framebuffer.o src/ftp.o src/gif.o src/html.o src/html_gr.o src/html_r.o src/html_tbl.o src/http.o \
 src/https.o src/img.o src/imgcache.o src/ipret.o src/javascr.o src/javascript.o src/jpeg.o src/jsint.o \
 src/kbd.o src/language.o src/links_icon.o src/listedit.o src/lru.o src/mailto.o src/main.o src/md5.o \
 src/md5hl.o src/menu.o src/memory.o src/ns.o src/objreq.o src/os_dep.o src/pmshell.o src/png.o src/pomocny.o \
 src/regexp.o src/sched.o src/select.o src/session.o src/smb.o src/svgalib.o src/terminal.o src/tiff.o \
 src/types.o src/url.o src/view.o src/view_gr.o src/win32.o src/x.o src/xbm.o

PSP_OBJS = src/psp_main.o src/psp.o src/psp_network.o src/psp_utility.o src/psp_diag.o src/psp_perf.o src/psp_tls.o src/psp_kirk.o $(KIRK_BUILD)/embedded.o $(KIRK_BUILD)/kirk_imports.o src/psp_memory.o src/psp_oom.o src/psp_nf_ui.o src/psp_nf_icons.o src/psp_me_draw.o src/psp/pspgu.o \
 src/psp/screen/Screen.o src/psp/vram/valloc.o src/psp/danzeff/danzeff.o

OBJS = $(LINKS_OBJS) $(PSP_OBJS)

# Keep the allocator probes as real malloc/realloc/free calls, matching the
# supplied PSP RAM diagnostic's build settings.
src/psp_memory.o src/psp_oom.o: CFLAGS += -fno-builtin-malloc -fno-builtin-calloc -fno-builtin-realloc -fno-builtin-free
src/psp_memory.o src/psp_main.o src/session.o src/psp_nf_ui.o: src/psp_memory.h
src/psp_nf_ui.o src/session.o src/view.o src/view_gr.o src/bfu.o: src/psp_nf_ui.h
src/psp_nf_ui.o src/default.o: src/psp_diag.h
src/psp_nf_ui.o src/psp_nf_icons.o: src/psp_nf_icons.h
src/psp_diag.o src/psp_utility.o src/psp_network.o src/psp_main.o src/main.o src/psp_memory.o src/psp_oom.o src/select.o src/sched.o src/psp/pspgu.o: src/psp_diag.h
src/psp_oom.o src/psp_main.o src/select.o src/session.o: src/psp_oom.h
src/psp_perf.o src/psp_diag.o src/psp_main.o src/select.o src/connect.o src/psp/pspgu.o: src/psp_perf.h
src/psp_network.o src/psp_utility.o src/psp/pspgu.o src/bfu.o src/jsint.o: src/psp_utility.h

# Static wolfSSL must precede the libraries it references. PSP system import
# stubs are supplied by psp-gcc specs and build.mak; do not list them twice.
LIBDIR += $(TLS_BUILD)/lib
LIBS = -lwolfssl -lstdc++ -lpng -ljpeg -lz -lm -lpsputility -lpspgum -lpspgu -lpsprtc

# Media Engine draw backend (custom firmware; src/psp_me_draw.c). `make ME_DRAW=0` runs the same
# draw commands synchronously on the main CPU instead.
ME_DRAW ?= 1
ME_DIR = third_party/psp-media-engine-custom-core
ME_PREFIX = third_party/me-core-install
ifeq ($(ME_DRAW),1)
CFLAGS += -DNH_USE_ME=1 -I$(ME_PREFIX)/include
LIBDIR += $(ME_PREFIX)/lib
LIBS := -lme-core -lme-core-lib $(LIBS)
# the ME entry code is only reachable from the ME itself: keep it through --gc-sections
LDFLAGS += -Wl,--undefined=meLibHandler
endif
EXTRA_CLEAN = $(KIRK_BUILD) $(ME_PREFIX) $(ME_DIR)/build-psp

# ---- KIRK 0x0F randomness helper (kernel PRX embedded into the EBOOT) ----
# Separate module/library ("kirkrng") so it never clashes with the ME core's "kcall".
$(KIRK_BUILD):
	mkdir -p $(KIRK_BUILD)

$(KIRK_BUILD)/exports.c: $(KIRK_DIR)/kernel/exports.exp | $(KIRK_BUILD)
	psp-build-exports -b $< > $@

$(KIRK_BUILD)/kirkrng.elf: $(KIRK_DIR)/kernel/main.c $(KIRK_BUILD)/exports.c
	psp-gcc -Os -G0 -Wall -Wno-narrowing -I$(PSPSDK)/include -nostartfiles -Wl,-q \
		-Wl,-T$(PSPSDK)/lib/linkfile.prx -Wl,-zmax-page-size=128 -Wl,--strip-all \
		$^ -L$(PSPSDK)/lib -lpspkernel -o $@

$(KIRK_BUILD)/kirkrng.prx: $(KIRK_BUILD)/kirkrng.elf
	psp-prxgen $< $@
	psp-fixup-imports $@

$(KIRK_BUILD)/embedded.c: $(KIRK_BUILD)/kirkrng.prx
	cd $(KIRK_BUILD) && xxd -i kirkrng.prx > embedded.c

# psp-build-exports -s writes <library>.S into the current directory (it does
# not print to stdout), so run it inside the build dir and use that file.
$(KIRK_BUILD)/kirkrng.S: $(KIRK_DIR)/kernel/exports.exp | $(KIRK_BUILD)
	cd $(KIRK_BUILD) && psp-build-exports -s $(abspath $<)

$(KIRK_BUILD)/kirk_imports.o: $(KIRK_BUILD)/kirkrng.S
	psp-gcc -I$(PSPSDK)/include -I$(PSPSDK)/lib -c $< -o $@

$(KIRK_BUILD)/embedded.o: $(KIRK_BUILD)/embedded.c
	psp-gcc -Os -G0 -c $< -o $@

src/psp_tls.o src/psp_kirk.o: $(KIRK_DIR)/kirk_rng.h src/psp_kirk.h

.PHONY: all tls-deps tls-check dist clean-dist clean-tls psplink-run
all: tls-check $(TARGET).prx EBOOT.PBP dist

# Verifies the pinned archive already bundled in this ZIP, unpacks it locally,
# then builds/caches the PSP static library. This target never accesses network.
tls-deps:
	./tools/bootstrap-tls.sh

tls-check: tls-deps
	@test -f "$(TLS_BUILD)/lib/libwolfssl.a" || { \
		echo "Missing PSP wolfSSL library. Run 'make tls-deps'." >&2; exit 1; }
	@test -f "$(TLS_BUILD)/include/wolfssl/options.h" || { \
		echo "Missing generated wolfSSL headers. Run 'make tls-deps'." >&2; exit 1; }
	@test -f src/ca_bundle.h || { \
		echo "Missing CA bundle metadata: src/ca_bundle.h" >&2; exit 1; }
	@test -f .links/ca_bundle.der || { \
		echo "Missing external CA bundle: .links/ca_bundle.der" >&2; exit 1; }
	@test "$$(wc -c < .links/ca_bundle.der | tr -d ' ')" = 126910 || { \
		echo "Invalid external CA bundle size: expected 126910 bytes" >&2; exit 1; }
	@grep -q '^#define CUSTOM_RAND_GENERATE_SEED links2_tls_seed' \
		"$(TLS_BUILD)/include/wolfssl/options.h" || { \
		echo "wolfSSL options do not match this PSP RNG hook; run 'make tls-deps'." >&2; exit 1; }
	@grep -q '^#define NO_FILESYSTEM' "$(TLS_BUILD)/include/wolfssl/options.h"
	@grep -q '^#define SINGLE_THREADED' "$(TLS_BUILD)/include/wolfssl/options.h"
	@grep -q '^#define HAVE_ALPN' "$(TLS_BUILD)/include/wolfssl/options.h"
	@grep -q '^#define HAVE_TLS_EXTENSIONS' "$(TLS_BUILD)/include/wolfssl/options.h"
	@grep -q '^#define WC_RSA_PSS' "$(TLS_BUILD)/include/wolfssl/options.h"
	@grep -q '^#define SIZEOF_LONG 4$$' "$(TLS_BUILD)/include/wolfssl/options.h" || { \
		echo "wolfSSL options must define SIZEOF_LONG=4 for Allegrex." >&2; exit 1; }
	@grep -q '^#define SIZEOF_LONG_LONG 8$$' "$(TLS_BUILD)/include/wolfssl/options.h" || { \
		echo "wolfSSL options must define SIZEOF_LONG_LONG=8 for Allegrex." >&2; exit 1; }

# Current PSPSDK supplies compiler, system include paths, default import libs
# and EBOOT packaging. It also supplies the standard clean target.
include $(PSPSDK)/lib/build.mak

# Keep the Allegrex integer ABI definitions after build.mak has set its flags.
# wolfSSL types.h requires SIZEOF_LONG_LONG=8 for its CTC_SETTINGS selector.
CFLAGS += -DSIZEOF_LONG=4 -DSIZEOF_LONG_LONG=8 -std=gnu89
CXXFLAGS += -DGUSCREEN

src/http.o src/jsint.o: src/psp_browser_compat.h

# the ME headers use the plain `asm` keyword
src/psp_me_draw.o: CFLAGS += -std=gnu99
src/psp_me_draw.o src/psp/pspgu.o: src/psp_me_draw.h

ifeq ($(ME_DRAW),1)
# Builds the vendored Media Engine custom-core library into a private prefix (no write access to the
# pspdev tree needed). Needs: pspdev toolchain (psp-prxgen, psp-fixup-imports, psp-build-exports), cmake, xxd.
ME_DIR_ABS = $(abspath $(ME_DIR))
ME_PREFIX_ABS = $(abspath $(ME_PREFIX))
$(ME_PREFIX)/lib/libme-core.a:
	@for tool in cmake xxd psp-prxgen psp-fixup-imports psp-build-exports; do \
		command -v $$tool >/dev/null 2>&1 || { echo "ME core build: '$$tool' not found"; exit 1; }; \
	done
	mkdir -p $(ME_PREFIX_ABS)/lib $(ME_PREFIX_ABS)/include/me-core-mapper/kernel $(ME_DIR_ABS)/build-psp
	cd $(ME_DIR_ABS)/build-psp && PSPDEV="$${PSPDEV:-$$(psp-config --pspdev-path)}" && export PSPDEV && \
		{ cmake .. > cmake.log 2>&1 || { cat cmake.log; exit 1; }; } && \
		$(MAKE) -j$(NPROC) me-core me-core-lib && \
		cp libme-core.a libme-core-lib.a $(ME_PREFIX_ABS)/lib/
	for h in $(ME_DIR_ABS)/*.h; do \
		case "$$h" in *me-core-mapping.def.h) ;; *) cp "$$h" $(ME_PREFIX_ABS)/include/me-core-mapper/ ;; esac; \
	done
	cp $(ME_DIR_ABS)/kernel/*.h $(ME_PREFIX_ABS)/include/me-core-mapper/kernel/
src/psp_me_draw.o: $(ME_PREFIX)/lib/libme-core.a
$(TARGET).elf: $(ME_PREFIX)/lib/libme-core.a
endif

$(TARGET).elf: | tls-check

# Drop unused function/data sections from the final PRX/ELF. Keep PSPSDK's
# default PRX export table as a GC root; it is not referenced by app code.
# The ME core's kcall import stubs (a library loaded at run time) stay unbound when --gc-sections is on
# (kcall/kinit then return 0 without doing anything), so garbage collection is off while ME_DRAW=1.
ifneq ($(ME_DRAW),1)
LDFLAGS += -Wl,--gc-sections
endif
LDFLAGS += -Wl,--undefined=__library_exports

ifeq ($(LINK_VERBOSE),1)
LDFLAGS += -v
endif

dist: EBOOT.PBP
	mkdir -p dist/Links2/graphics dist/Links2/.links
	cp EBOOT.PBP dist/Links2/EBOOT.PBP
	cp graphics/*.png dist/Links2/graphics/
	cp links.cfg html.cfg dist/Links2/.links/
	cp .links/bookmarks.html dist/Links2/.links/bookmarks.html
	cp .links/font_data.bin dist/Links2/.links/font_data.bin
	cp .links/ca_bundle.der dist/Links2/.links/ca_bundle.der
	mkdir -p dist/Links2/docs
	cp docs/README.md dist/Links2/docs/

clean-dist:
	rm -rf dist

# Keep the cached source archive, but discard the generated PSP wolfSSL build.
# Run 'make tls-deps' afterwards to rebuild it from the already-cached source.
clean-tls:
	rm -rf "$(TLS_BUILD)"
	$(RM) $(OBJS) $(TARGET).elf $(TARGET).prx EBOOT.PBP

# Build and launch on a PSP already waiting in PSPLINK over USB.
psplink-run:
	./psplink-run.sh
