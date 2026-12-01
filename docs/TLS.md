# Milestone 1: TLS for Links2 PSP

## Library choice

The browser uses **wolfSSL 5.9.4-stable**, built as one static PSP library.
Links keeps its own networking and HTTP implementation; wolfSSL only encrypts
and decrypts the existing socket stream. That preserves Links' redirects,
cookies, forms/POST, response parsing, resource loading and caching. The PSP
backend uses wolfSSL's socket callbacks rather than a second HTTP client.

Of the supplied projects, wolfSSL is the best fit for the transport layer:

| Project | Decision |
|---|---|
| `pspdev/psp-packages/wolfssl` | Useful PSP build reference, but the stock package does not include this port's custom seed/time hooks and bundled trust policy. |
| `chriopter/pspkit-https` | Best PSP-specific reference for wolfSSL configuration, Allegrex-friendly algorithms and socket integration. Its standalone downloader is not used, and its input sweep/entropy subsystem is intentionally not linked. |
| `minax2036-beep/PMSP` | Not used as the browser transport: a separate Sony HTTP/HTTPS request path would duplicate Links' own HTTP engine and its form/POST behavior. |
| `talkingchevrolet/tls4psp` | Not used as the transport: the browser needs TLS sessions driven by Links' socket event loop, not a separate blocking request API. |

The PSP-specific build keeps TLS 1.2 and TLS 1.3, X25519, P-256 fallback,
ChaCha20-Poly1305, AES-128/256-GCM fallbacks, SNI, ALPN for HTTP/1.1, RSA-PSS,
and RSA-4096 certificate signature verification capacity. ChaCha20-Poly1305 is first in the offered
cipher list because Allegrex has no AES acceleration. wolfSSL's static library
is built with `WOLFSSL_USER_IO`, `NO_DEV_RANDOM`, `NO_FILESYSTEM`, `SINGLE_THREADED`,
`CUSTOM_RAND_GENERATE_SEED`, `USER_TICKS`, `SP_INT_BITS=4096`, alternate certificate chains, and legacy
zero-serial parsing.

## Date and trust policy

The browser ships 119 public root certificates from the `certifi` Mozilla-root
bundle dated **20 May 2026** in `.links/ca_bundle.der`. They are stored as
concatenated DER certificates, not PEM. A small offset table remains in the
executable; TLS initialization reads one certificate at a time and loads it
into one shared wolfSSL context. The temporary DER buffer is reused for each
certificate and released when TLS initialization returns, so the full bundle
is not resident in application memory. The roots are still parsed only once, not per connection.

**Peer certificate validity dates are checked against the PSP RTC.** The
wolfSSL `XTIME()` hook calls `sceRtcGetCurrentClock()` with timezone `0` (UTC)
and converts that `ScePspDateTime` using `sceRtcGetTime_t()`. It does not use
libc `time()` or the monotonic kernel uptime counter. If the RTC read or
conversion fails, the hook returns epoch zero and records a `TLS_CLOCK` error;
certificate verification then fails closed.

The separate `LowResTimer()` and `TimeNowInMilliseconds()` hooks continue to
use `sceKernelGetSystemTimeWide()` for elapsed-time calculations, TLS session
timeouts and TLS 1.3 ticket timing. The bundled trust anchors are loaded with
`WOLFSSL_LOAD_FLAG_DATE_ERR_OKAY` so a trust-anchor certificate's own validity
period does not prevent installing it as a trust anchor; this does not disable
date validation for certificates presented by HTTPS servers. Chain signatures,
issuer trust and exact hostname/IP matching remain mandatory. Expired or not-yet-
valid server certificates are rejected.

The bundled root list will age as CAs are added or removed. Refreshing trust
requires replacing `.links/ca_bundle.der` and its matching count/offset metadata
in `src/ca_bundle.h` from a current Mozilla-derived bundle; there is no online
root updater in this milestone. The Makefile checks for the external asset and
its expected 126,910-byte size before building.

## Random seed and clock

wolfSSL's Hash-DRBG needs a seed callback because the PSP does not provide
`/dev/urandom`. The local `links2_tls_seed()` hook draws seed bytes from KIRK
command `0x0F` (KIRK's hardware-noise-seeded generator) through a small kernel
helper module (`third_party/kirk-rng`, loaded from an embedded PRX at TLS init).
Each draw yields 20 bytes; larger requests use several draws. There is no
software fallback: if the KIRK helper cannot load or a draw fails, HTTPS stays
disabled and plain HTTP keeps working. It is automatic: **no controller input,
no seed file and no startup delay**.

`LowResTimer()` and `TimeNowInMilliseconds()` use the PSP monotonic
system-time counter for TLS session and ticket timers. `XTIME()` is deliberately
different: it reads the PSP RTC in UTC and supplies Unix epoch time to X.509
certificate date validation.

## Building offline and dependency contents

Install PSPDEV/PSPSDK and CMake, and ensure `psp-gcc`, `psp-g++`,
`psp-config`, `cmake`, `make`, `tar`, and `sha256sum` (or `shasum`) are on
`PATH`. Set `PSPDEV` to the PSPDEV toolchain root.

A PSP-targeted, build-pruned wolfSSL 5.9.4-stable **source archive is included
in this ZIP** at `third_party/sources/wolfssl-5.9.4-stable.tar.gz`. It retains
the TLS/cryptographic source units selected by this project's CMake build,
internal and public headers, CMake configuration, and the small files required
by CMake's install step. Unused tests, documentation, IDE projects, examples,
and source implementations for unrelated CPU/platform targets are excluded.

The archive is derived from the upstream wolfSSL 5.9.4-stable release (upstream
archive SHA-256: `7256bfc89b183a75183806c7debfa203443873b0b4a562e1b80d68e01b45ac57`).
The included curated archive has its own pinned SHA-256, checked before
extraction. It is intentionally not a complete, general-purpose wolfSSL source
distribution. The CA offset metadata in `src/ca_bundle.h`, all Links2 sources,
PSP-specific TLS glue, and the build scripts are also included. The DER trust
bundle itself is a separate runtime asset at `.links/ca_bundle.der`. The build has no curl/wget fallback, Git clone,
submodule, package manager, or network fetch; it fails locally if the bundled
archive is absent or has the wrong checksum.

```sh
make clean
make
```

The Makefile defaults to all online CPU cores for the Links2 build, and the
wolfSSL CMake build also uses all online cores. You can override the default
with an explicit `make -jN` if desired. The first build extracts the bundled
archive and compiles wolfSSL for the locally installed PSPDEV toolchain; later
builds reuse the local static library. `make clean-tls` removes that generated
library, but retains the bundled archive, so rebuilding remains offline.

PSPDEV/PSPSDK and CMake are the user's installed build tools, not downloaded
project dependencies. A prebuilt wolfSSL `.a` is intentionally not shipped:
it must be compiled for the user's PSPDEV toolchain and ABI.

## PSP-1000 memory notes

The CA bundle is roughly 127 KiB in DER form and is stored as the external
`.links/ca_bundle.der` asset. TLS initialization reads it one certificate at a
time into a reusable 4 KiB temporary buffer and loads each root into the shared
wolfSSL context; the full DER bundle is not embedded in the EBOOT. A normal
HTTPS connection adds one wolfSSL session. No separate entropy collector,
duplicate HTTP engine, or input-sweep UI is linked. TLS memory usage is logged around CA
loading as `TLS_MEMORY` so the actual heap cost can be checked on PSP-1000
hardware/PPSSPP.

## Validation limits

This environment has no PSP compiler or emulator. The modified C sources can
be syntax-checked with host GCC and API stubs, but that does not establish that
the PSP wolfSSL static library links, that import fixup succeeds, or that a TLS
handshake fits the PSP-1000 heap. The target build and HTTPS browsing still need
to be validated on your PSPDEV installation and emulator/hardware. Useful log
records are `TLS_INIT`, `TLS_MEMORY`, `TLS_VERIFY`, `TLS_HANDSHAKE` and
`TLS_IO`.

### PSP certificate-date verification

The verify callback reads its error and depth through
`wolfSSL_X509_STORE_CTX_get_error()` and
`wolfSSL_X509_STORE_CTX_get_error_depth()`. Do not access the store context
fields directly: wolfSSL conditionally changes that structure's layout based
on build options, and application/library layout differences can otherwise
make a real certificate error appear as error 0. All peer-chain verification
errors, including certificate not-before/not-after failures, are fatal.


## HTTP compatibility and diagnostics update

- Structured network, TLS, resolver, thread, graphics-thread, startup, session, and memory diagnostics go to `links2.log`. The PSP malloc-probe memory measurement is logged as `MEMORY` with the total in MB/bytes, probe duration, and sample number; samples are scheduled three seconds apart. stdout/stderr remain attached to the PSP debug screen so startup progress is visible before the browser renderer starts.
- HTTP 102/103 informational responses (including `103 Early Hints`) are skipped before parsing the final response. `101 Switching Protocols` remains unsupported.
- Requests advertise `Accept-Encoding: identity`; this client has no gzip/Brotli decoder.
- HTTP response status/version/header size and final content type, length, transfer encoding and content encoding are logged to identify server-side rejection or unsupported response formats. TLS plaintext read/write byte counts are also logged.

- The PSP startup page now uses DuckDuckGo Lite (`https://lite.duckduckgo.com/lite/`), a text-oriented search view. Google Search now gates JavaScript-disabled browsers with an update-browser page.
- For Reddit, try `https://old.reddit.com/` (or keep the same path and replace only the host) when logged in. Modern `www.reddit.com` is a JavaScript-heavy app and cannot be made fully functional by this legacy Links renderer. Reddit began requiring login for Old Reddit in July 2026 and announced further limits for accounts that have not used Old Reddit recently.


### PSP text-browser compatibility corrections

- `select.c` logs only actionable select anomalies and errors: stale fd bits
  retained on timeout, returned fd-set/count mismatches, and select failures.
  Normal idle wait/return reports are omitted. A zero return is treated as a
  timeout; stale input bits are cleared rather than dispatched as false
  read/error notifications. Repeated stale-timeout diagnostics are throttled
  exponentially to avoid writing a log entry on every idle poll.
- stdout/stderr remain on the PSP debug screen during startup. Structured
  diagnostics continue to use the dedicated `links2.log` writer.
- The default homepage is DuckDuckGo Lite, a server-rendered text search view.
  Google Search now presents a JavaScript/browser-update gate to browsers
  without modern JavaScript, so the `nojs=1` URL is not a reliable PSP default.
- Links2 is a legacy HTML/CSS/JavaScript engine. It can render server-delivered
  text pages, but it cannot run current JavaScript-heavy single-page apps such
  as the modern Reddit interface. Old Reddit is server-rendered but is now
  login-gated and subject to additional recent-use restrictions.


### M2 HTTPS response-body and memory correction

HTTP body reads now re-arm the socket descriptor saved in the read buffer. The
connection's `sock1` field is mutable scheduler state and must not be used as
the source of truth after response data has already arrived. This is particularly
important for chunked HTTPS responses, where the TLS socket must remain watched
while the HTTP parser incrementally consumes the body. PSP logs now record the
read-buffer descriptor and connection descriptor when arming the next read.

The common read buffer is 16 KiB instead of 64,240 bytes. wolfSSL returns TLS
plaintext incrementally, and Links already supports incremental HTTP parsing;
this saves about 48 KiB for each active connection without imposing a response
size limit.

The run log also contains two verification failures with wolfSSL error `-322`,
which wolfSSL 5.9.4 defines as `DOMAIN_NAME_MISMATCH`. Those are genuine
certificate hostname mismatches, not RTC/date failures. They remain fatal:
disabling hostname verification would make HTTPS browsing insecure.


The wolfSSL PSP I/O callbacks retain the connected socket number as an opaque
pointer-sized value. They must not retain the address of Links' `c->sock1` field:
that field is mutable scheduler state and may be reassigned while a TLS session
exists. The immutable value avoids an allocation and keeps all wolfSSL reads and
writes on the descriptor used for the handshake.


### M3 modern-site compatibility

The PSP build enables wolfSSL ALPN and offers only `http/1.1`; Links does not
implement HTTP/2. Servers without ALPN remain usable through the continue-on-
mismatch policy. The PSP default User-Agent is a reduced modern mobile browser
string rather than the old `Mozilla/4.0 (PSP; 2.00)` value, which was a major
source of browser-support gating. Existing configs with that exact old value
are migrated at request time; custom User-Agent settings remain respected.

This improves server-side browser selection and protocol negotiation; it does
not add a modern DOM, CSS layout engine or a full JavaScript runtime.
