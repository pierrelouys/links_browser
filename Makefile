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

PSPSDK = $(shell psp-config --pspsdk-path)

INCDIR = third_party/build/wolfssl/include . psp psp/danzeff psp/screen psp/vram
TLS_VERSION = 5.9.4-stable
TLS_BUILD = third_party/build/wolfssl

CFLAGS = -O2 -G0 -Wall -DPSP -DHAVE_CONFIG_H -DDANZEFF_SCEGU -DHAVE_SSL
CXXFLAGS = -std=gnu++11 -fno-exceptions -fno-rtti

LINKS_OBJS = \
 af_unix.o auth.o beos.o bfu.o block.o bookmarks.o builtin.o cache.o \
 charsets.o connect.o context.o cookies.o default.o dip.o directfb.o \
 dither.o dns.o drivers.o error.o file.o finger.o font_include.o \
 framebuffer.o ftp.o gif.o html.o html_gr.o html_r.o html_tbl.o http.o \
 https.o img.o imgcache.o ipret.o javascr.o javascript.o jpeg.o jsint.o \
 kbd.o language.o links_icon.o listedit.o lru.o mailto.o main.o md5.o \
 md5hl.o menu.o memory.o ns.o objreq.o os_dep.o pmshell.o png.o pomocny.o \
 regexp.o sched.o select.o session.o smb.o svgalib.o terminal.o tiff.o \
 types.o url.o view.o view_gr.o win32.o x.o xbm.o

PSP_OBJS = psp_main.o psp.o psp_network.o psp_diag.o psp_tls.o psp_memory.o psp_oom.o psp/pspgu.o \
 psp/screen/Screen.o psp/vram/valloc.o psp/danzeff/danzeff.o

OBJS = $(LINKS_OBJS) $(PSP_OBJS)

# Keep the allocator probes as real malloc/realloc/free calls, matching the
# supplied PSP RAM diagnostic's build settings.
psp_memory.o psp_oom.o: CFLAGS += -fno-builtin-malloc -fno-builtin-calloc -fno-builtin-realloc -fno-builtin-free
psp_memory.o psp_main.o session.o: psp_memory.h
psp_diag.o psp_main.o psp_memory.o psp_oom.o select.o psp/pspgu.o: psp_diag.h
psp_oom.o psp_main.o select.o session.o: psp_oom.h

# Static wolfSSL must precede the libraries it references. PSP system import
# stubs are supplied by psp-gcc specs and build.mak; do not list them twice.
LIBDIR += $(TLS_BUILD)/lib
LIBS = -lwolfssl -lstdc++ -lpng -ljpeg -lz -lm -lpspgum -lpspgu -lpsprtc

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
	@test -f ca_bundle.h || { \
		echo "Missing bundled root certificates: ca_bundle.h" >&2; exit 1; }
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

http.o jsint.o: psp_browser_compat.h

$(TARGET).elf: | tls-check

ifeq ($(LINK_VERBOSE),1)
LDFLAGS += -v
endif

dist: EBOOT.PBP
	mkdir -p dist/Links2/graphics dist/Links2/.links
	cp EBOOT.PBP dist/Links2/EBOOT.PBP
	cp graphics/*.png dist/Links2/graphics/
	cp links.cfg html.cfg dist/Links2/.links/
	cp .links/bookmarks.html dist/Links2/.links/bookmarks.html
	cp dithertable.bin dist/Links2/
	cp README.md CONTROLS.md TLS.md PSPLINK.md MILESTONE-2.md MILESTONE-3.md dist/Links2/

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
