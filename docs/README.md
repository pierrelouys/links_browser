# Links2 for PSP

Standalone PSP homebrew port of **Links 2.1pre23**. This repository contains
only the browser and its PSP support code.

## Project contents

- Standalone `EBOOT.PBP` target using the native PSP GU renderer.
- NetFront-style interface and button layout (see `docs/CONTROLS.md`). The tool bar icons and button symbols are read from the firmware's own `flash0:/vsh/resource/htmlviewer.res` at start-up (nothing from it is bundled); without that file the built-in pixel icons are used.
- Danzeff on-screen keyboard.
- No SDL sources or SDL link dependencies.
- PSP infrastructure networking bootstrap using the system common/INET modules.
- Links' existing HTTP/HTTPS protocol engine, with wolfSSL 5.9.4, SNI,
  HTTP/1.1 ALPN, RSA-PSS, hostname verification and an embedded
  Mozilla-derived root bundle.
- Startup URL and built-in Home URL: DuckDuckGo Lite (`https://lite.duckduckgo.com/lite/`), a text-oriented search page.

## Build

Install PSPDEV/PSPSDK and CMake, and ensure `psp-gcc`, `psp-g++`, `psp-config`,
`cmake`, `make` and the PSPSDK tools are on `PATH`. Set `PSPDEV` to the
PSPDEV toolchain root. The required wolfSSL 5.9.4 source archive is already
bundled under `third_party/sources/`; the build does not fetch dependencies
from the network.

```sh
make clean
make
```

The Makefile automatically uses all online CPU cores (the wolfSSL CMake build
does too). The first build verifies the wolfSSL source archive already inside
this ZIP, extracts it and builds/caches the PSP static library. There are no
network downloads, Git clones, submodules, PSPRadio or SDL dependencies. The
installed PSPDEV/PSPSDK toolchain and CMake are still required to compile for
your PSP environment.
See [TLS.md](TLS.md) for the backend choice, date policy, seed hook and
dependency details. [MILESTONE-3.md](MILESTONE-3.md) records modern-site
User-Agent/ALPN compatibility changes and the next validation targets.
Runtime diagnostics, including three-second PSP RAM samples, are written to
`links2.log` beside the EBOOT launch directory. TLS/network startup and the
individual Links initialization steps are printed to the PSP debug screen
before the browser renderer starts.

On PSP, an unset (or old default PSP) `fake_useragent` uses a reduced Chrome 158
mobile User-Agent to avoid 2007-browser compatibility gates. This is only a
server-side hint: it does not add Chromium's DOM, CSS or JavaScript APIs. A
custom `fake_useragent` setting still overrides it.

The build produces both `EBOOT.PBP` and an unencrypted `Links2.prx` for
PSPLINK, and stages a portable install bundle at `dist/Links2/`. Copy its
contents to a homebrew directory supported by your PSP launcher. The
`graphics/` folder is required by Danzeff; `.links/` contains Links
preferences, the preloaded `bookmarks.html` test set covering HTTPS, HTTP,
redirects and lightweight pages, plus the required `font_data.bin` and
`ca_bundle.der` assets. Font glyphs and CA certificates are read from these
external files rather than embedded in the executable, so keep both files in
`.links/` when installing or updating the browser.

### One-command PSPLINK launch

With PSPLINK already running on the connected PSP, run `./psplink-run.sh`
(or `make psplink-run`). It builds the app, starts `usbhostfs_pc`, connects
`pspsh`, launches `./Links2.prx` on the PSP automatically, and leaves an
interactive PSPLINK shell open. See [PSPLINK.md](PSPLINK.md) for WSL USB
passthrough and one-time USB permission setup.

The Makefile includes the installed PSPSDK `build.mak`. C sources use GNU89;
C++ sources use GNU++11. The PSP screen source is compiled with `-DGUSCREEN`,
matching the GU screen library configuration. The Makefile uses the standard
PSPSDK `clean` recipe and has a separate `clean-tls` target for the cached
third-party library.

## TLS policy

TLS 1.2 and TLS 1.3 are enabled. Peer certificate validity dates are checked
against UTC from the PSP RTC (`sceRtcGetCurrentClock`); monotonic kernel time
remains dedicated to TLS elapsed-time timers. Trust-chain signatures, issuer
trust and hostname verification are also enforced. The seed hook is
deliberately automatic and lightweight, but it is not a cryptographically
strong entropy source. See [TLS.md](TLS.md).

## Validation

No PSP cross-compiler or emulator is available in this environment. Host
`gcc -fsyntax-only` checks can catch C syntax and many declaration problems,
but the actual PSPSDK build, import fixup, TLS handshakes and PSP-1000 memory
usage require device/emulator validation.


### PSP wolfSSL build compatibility follow-up

The PSP wolfSSL build force-includes `tools/wolfssl_seed.h`. wolfSSL 5.9.4
uses `getpid()` in its RNG fork-detection path; because PSP has no POSIX
process model, the PSP-only compatibility header maps this to
`sceKernelGetThreadId()`. This is safe for the configured single-threaded
wolfSSL build and avoids adding a POSIX process shim.


### PSP MIPS wolfSSL integer-size setting

The PSP MIPS32 compiler does not match wolfSSL's built-in architecture list for
`SIZEOF_LONG_LONG`, even though its ABI supports 64-bit `long long`. The PSP
build therefore defines `SIZEOF_LONG_LONG=8` explicitly for both wolfSSL and
Links2 translation units. This resolves wolfSSL's `bad math long / long long
settings` preprocessor error and keeps its compile-time math setting consistent
across the library and application.


### wolfSSL math-size guard follow-up

Allegrex uses 32-bit `long` and 64-bit `long long`. Both sizes are now passed
to the PSP build, and `psp_tls.h` reasserts them after wolfSSL's generated
`options.h` but before `ssl.h` includes `wolfcrypt/types.h`. This prevents
`options.h` from leaving the application translation unit with an incomplete
`CTC_SETTINGS` selection.


### PSP math configuration guard

The final PSPSDK `CFLAGS` assignment (after `build.mak`) explicitly supplies
`SIZEOF_LONG=4` and `SIZEOF_LONG_LONG=8`; the generated wolfSSL options header
is also checked for both exact values. `psp_tls.h` reasserts these definitions
after `wolfssl/options.h` and before including `wolfssl/ssl.h`, so the PSP
application translation units and the wolfSSL library use the same Allegrex
math-size selection.


### M1 SNI build fix

The PSP wolfSSL build explicitly enables Server Name Indication (SNI) in both
CMake (`WOLFSSL_SNI`) and the generated public options (`HAVE_SNI`). The
bootstrap cache check requires `HAVE_SNI`, so an older cached wolfSSL build
without SNI is rebuilt instead of silently reused. This is required by
`psp_tls.c`, which sets the hostname SNI extension for HTTPS virtual hosts.


### PSPSDK display pixel-format compatibility

The display API's RGB565 enum is `PSP_DISPLAY_PIXEL_FORMAT_565` (without the
GU texture-format suffix `0`). `Screen.cpp` uses that display enum while
retaining `GU_PSM_5650` and `GU_COLOR_5650` for GU rendering.


### PSP-1000 startup heap sizing

Newlib's heap is allocated dynamically from the largest currently free user
partition block. `PSP_HEAP_SIZE_KB(-2048)` selects PSPSDK's negative-size mode;
`PSP_HEAP_THRESHOLD_SIZE_KB(1024)` leaves 1 MiB outside the newlib heap for
network modules and other system allocations. This avoids the old fixed 18 MiB
contiguous allocation request that could fail before `main()` on PSP-1000.


### PSP browser compatibility

The PSP event loop includes a PPSSPP `select()` readiness-count workaround: if
the returned descriptor sets show ready sockets while `select()` reports zero,
Links dispatches the indicated callbacks rather than stalling. The HTTP parser
skips interim 1xx responses other than unsupported `101 Switching Protocols`,
and requests identity encoding because this legacy renderer has no gzip or
Brotli decoder. Modern JavaScript-driven sites remain outside the browser's
rendering capabilities.


### M2 HTTP/TLS body-read and PSP-1000 memory follow-up

The HTTP response-body reader now re-arms readiness on the socket stored in its
read buffer, rather than relying on the connection scheduler's `sock1` field.
The wolfSSL callbacks also retain the socket descriptor value, not a pointer to
mutable `sock1` state. Together these changes prevent the event loop and TLS I/O
from silently switching to a different descriptor during a response. Additional
`HTTP`/`TLS_IO` diagnostics record both descriptor values when a body read is armed.

The generic socket read allocation was reduced from 64,240 bytes to 16,384 bytes.
That is sufficient for a maximum-size TLS plaintext record and lets Links' existing
HTTP parser accumulate larger responses incrementally, reducing per-active-
connection memory use by approximately 48 KiB.

PXJS is not linked in this milestone. Its PSP runner uses an 8 MiB heap; the
embeddable VM defaults to 4 MiB and its example uses 6 MiB. The supplied log's
1.1 MiB free-memory figure is outside the newlib application heap, so it does
not tell us how much Links heap remains. Replacing the existing JS interpreter
also requires DOM/host-API integration. PXJS is therefore deferred until actual
heap headroom and a small, useful browser API can be measured rather than
adding an unvalidated multi-megabyte allocation.
