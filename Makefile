# Standalone Links2 homebrew build for current PSPSDK / PSPDEV.
# Native PSP GU backend.

TARGET = Links2
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Links2 PSP

PSPSDK = $(shell psp-config --pspsdk-path)

INCDIR = . psp psp/danzeff psp/screen psp/vram
# Keep the C dialect out of CFLAGS here: current PSPSDK build.mak copies
# CFLAGS into CXXFLAGS before appending C++-specific options.
CFLAGS = -O2 -G0 -Wall -DPSP -DHAVE_CONFIG_H -DDANZEFF_SCEGU
CXXFLAGS = -std=gnu++11 -fno-exceptions -fno-rtti

# Browser core. Platform drivers are retained in source, but only PSP GU is
# enabled by config.h and only this backend is linked into the EBOOT.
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

PSP_OBJS = psp_main.o psp.o psp_network.o psp_diag.o psp/pspgu.o \
 psp/screen/Screen.o psp/vram/valloc.o psp/danzeff/danzeff.o

OBJS = $(LINKS_OBJS) $(PSP_OBJS)

# Keep third-party libraries first, followed by the only two PSP libraries
# this project must add explicitly. PSPSDK build.mak appends its standard PSP
# imports after LIBS, and the psp-gcc *lib specs append another set of SDK
# imports (including pspnet_inet, pspnet_resolver, psputility, pspsdk,
# pspmodinfo and pspuser) after the command-line libraries. NEVER list those
# spec-provided libraries here: doing so splits their module stubs and makes
# psp-fixup-imports report "stubs out of order".
LIBS = -lstdc++ -lpng -ljpeg -lz -lm -lpspgum -lpspgu
PSP_GCC_SPEC_LIBS = -lpsputility -lpsprtc -lpspnet_inet -lpspnet_resolver -lpspsdk -lpspmodinfo -lpspuser

.PHONY: all clean dist
all: EBOOT.PBP dist

# Current PSPSDK supplies compiler, system include paths and EBOOT packaging.
include $(PSPSDK)/lib/build.mak

# Catch accidental explicit copies of libraries that psp-gcc supplies from
# its specs. build.mak's own default libraries are intentionally not in this
# list; these are the extra libraries supplied by the compiler driver.
ifneq ($(filter $(PSP_GCC_SPEC_LIBS),$(LIBS)),)
$(error Do not explicitly link PSP GCC spec libraries: $(filter $(PSP_GCC_SPEC_LIBS),$(LIBS)))
endif

# Optional detailed traces:
#   make clean && make LINK_VERBOSE=1 FIXUP_VERBOSE=1
ifeq ($(LINK_VERBOSE),1)
LDFLAGS += -v
endif
ifeq ($(FIXUP_VERBOSE),1)
FIXUP = psp-fixup-imports -v
endif

# build.mak has already constructed CXXFLAGS from CFLAGS at this point.
# Apply the legacy C dialect only to C compilation, avoiding a spurious
# '-std=gnu89 is valid for C but not for C++' diagnostic from psp-g++.
CFLAGS += -std=gnu89
# Screen.cpp was historically built as libguscreen with this define.
# Without it, sceGuInit/framebuffer setup is compiled out while pspgu.cpp
# still submits GU lists, causing invalid memory accesses at startup.
CXXFLAGS += -DGUSCREEN

# Do not add Makefile as a normal prerequisite of $(TARGET).elf: the
# PSPSDK build.mak link recipe uses $^, which would pass the literal
# Makefile to the linker.  After changing build flags, run `make clean`.

dist: EBOOT.PBP
	mkdir -p dist/Links2/graphics dist/Links2/.links
	cp EBOOT.PBP dist/Links2/EBOOT.PBP
	cp graphics/*.png dist/Links2/graphics/
	cp links.cfg html.cfg dist/Links2/.links/
	cp dithertable.bin dist/Links2/
	cp README.md CONTROLS.md dist/Links2/

clean:
	$(RM) $(OBJS) $(TARGET).elf $(TARGET).prx EBOOT.PBP
	rm -rf dist
