# Milestone 3 — modern-site request compatibility

## What the supplied log actually says

The supplied log identifies itself as `build=2026-11-08-m1`; it is not a
runtime log from the M2 source archive. It therefore cannot validate M2's
later socket/body-read changes. It is still useful for identifying the
server-side and protocol clues below.

The earlier diagnosis over-focused on the first DuckDuckGo body read. The full
log contains a more useful comparison:

- Across the log there are 48 successful TLS handshakes and 60 HTTP 200
  responses. There are no `SSL_read failed` or `SSL_write failed` records.
- `https://github.com/` resolves, completes TCP, completes TLS 1.3 with
  `TLS_CHACHA20_POLY1305_SHA256`, and successfully writes its HTTP request.
  There is no subsequent `SSL_read` or HTTP status line for that request. This
  is a post-handshake HTTP request/compatibility stall, not a certificate
  chain failure.
- `https://www.reddit.com/` completes the same TLS 1.3 handshake, receives
  HTTP 200, and reads the complete 8,406-byte declared response body. The only
  two TLS handshake failures in this log are `-322` hostname mismatches for a
  different host; they are correctly rejected. Reddit's
  failure to display as a useful modern page is therefore not evidence that
  TLS failed; the small response is consistent with a JavaScript-heavy frontend
  that needs browser APIs the old Links renderer does not implement.
- The installed `links.cfg` explicitly forced
  `Mozilla/4.0 (PSP (PlayStation Portable); 2.00)` as its User-Agent. This is
  the strongest source-level explanation for browser-support gates such as
  Google's update-browser page, and it gives modern services a 2007 browser
  identity even though TLS itself is modern. Google does not appear in the
  supplied log, so its particular response is not log-confirmed.

GitHub's current browser-support documentation recommends current Chrome,
Edge, Firefox or Safari and warns that unsupported browsers may not work as
expected. Reddit's current support list likewise starts at modern browser
versions. The old PSP User-Agent is outside both sets.

## Implemented

1. **Restore visible startup progress.** `app_init_progress()` now writes each
   pre-renderer initialization steps directly to the PSP debug screen as well
   as to the log. Screen output stops once the GU renderer takes over, avoiding
   writes into its framebuffer; all later steps remain in `links2.log`.
2. **Modern mobile User-Agent by default on PSP.** The PSP no longer announces
   itself as `Mozilla/4.0 (PSP; 2.00)`. It requests the current reduced Android
   Chrome 158 mobile content path (Chrome 158 was released for Android on
   5 November 2026). The JavaScript navigator bridge now reports the same
   User-Agent plus matching `appName`, `appCodeName` and `appVersion` values.
   A user-specified fake User-Agent still takes precedence. This is a
   server-side compatibility hint, not a claim that Links implements Chrome;
   sites that feature-detect missing APIs can still refuse or fail. Existing
   configs containing the old hard-coded PSP User-Agent are migrated
   automatically to the new default.
3. **Explicit HTTP content negotiation.** Requests now advertise HTML and
   XHTML ahead of generic content, while continuing to request identity
   encoding because Links has no gzip/deflate/Brotli decoder.
4. **Modern TLS compatibility.** The wolfSSL build explicitly enables
   RSA-PSS (needed by modern TLS 1.3 certificate/signature suites) and ALPN.
   GitHub announced SHA-1 removal from HTTPS on 15 September 2026, so modern
   SHA-256/SHA-384 signature paths matter. ChaCha20 remains first for Allegrex;
   AES-128-GCM and AES-256-GCM are retained as fallbacks for narrower server
   cipher policies. The client offers only `http/1.1` via ALPN. Links has no
   HTTP/2 framing/parser, so it must never negotiate `h2`.
   `CONTINUE_ON_MISMATCH` preserves compatibility with older servers that do
   not implement ALPN; when no ALPN is selected, HTTP/1.1 is the expected
   fallback. The extra extension is small and adds no worker or large buffer.
   Certificate-chain and hostname verification remain enabled; no blanket
   SSL-verification bypass was introduced.
5. Added direct GitHub, GitHub Docs, Reddit and legacy Reddit entries to the
   test bookmarks.

## Deliberately not done

PXJS was inspected. It is a capable ES2023 engine, but its default embedded
heap is 4 MiB and the PSP runner uses 8 MiB. More importantly, it is a language
engine, not a browser DOM: it does not provide a document tree, layout, CSS,
DOM events, browser networking, or the full Web APIs modern single-page apps
expect. Links has a legacy, limited document/forms/frames bridge for its old
interpreter, but PXJS is not plug-compatible with that bridge. Dropping it in
would require porting those bindings and adding browser event/network APIs;
its 4 MiB default heap would also consume a substantial part of the PSP-1000
budget. The existing Links JavaScript heap limit remains at 1 MiB; increasing
it without a modern DOM/runtime would spend RAM without fixing the missing APIs.
PXJS would not make GitHub or modern Reddit work by itself, so a proper
integration is a separate project, not a quick TLS compatibility patch.

## Validation performed

- `gcc -fsyntax-only -std=gnu89 -DPSP -DHAVE_CONFIG_H` passed for
  `http.c`, `jsint.c`, `psp_tls.c`, `psp.c`, `psp_main.c`, and `main.c`;
  `connect.c` also passed with `-DHAVE_SSL`.
  Small PSP/wolfSSL API declaration stubs were used because PSPDEV is not
  installed here.
- The ALPN calls also passed a separate syntax probe against the actual
  wolfSSL 5.9.4 headers and CMake-generated `HAVE_ALPN` options.
- Built the bundled wolfSSL 5.9.4 source natively (host-only) with ALPN and
  RSA-PSS enabled. Runtime probes confirmed `wolfSSL_UseALPN("http/1.1")`
  succeeds and the expanded TLS 1.2/1.3 cipher list is accepted by
  `wolfSSL_CTX_set_cipher_list` (`result=1`). A local native wolfSSL client
  completed TLS 1.3 with `TLS_CHACHA20_POLY1305_SHA256` against an RSA test
  certificate, negotiated `http/1.1`, and received HTTP 200 from a local
  OpenSSL test server (verification was disabled for that first local
  self-signed test certificate). A separate test then used a self-signed
  RSA-PSS-signed certificate loaded as a trusted root with peer and hostname
  verification enabled; wolfSSL verified it, negotiated TLS 1.3/HTTP 1.1, and
  received HTTP 200. A server without ALPN also completed TLS 1.3 and returned
  HTTP 200 with no ALPN selection, confirming the fallback. TLS 1.2
  negotiated `TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256`; AES-256-only TLS
  1.2 and TLS 1.3 servers negotiated `TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384`
  and `TLS_AES_256_GCM_SHA384`. All returned HTTP 200 over HTTP/1.1. These
  host tests do not replace a PSP cross-build or a device handshake test.
- `sh -n tools/build-wolfssl tools/bootstrap-tls.sh` passed.
- Confirmed the bundled wolfSSL 5.9.4 CMake project has `WOLFSSL_ALPN` and
  `WOLFSSL_RSA_PSS` options. The bootstrap and Makefile now require
  `HAVE_ALPN`, `HAVE_TLS_EXTENSIONS` and `WC_RSA_PSS`, so a stale build without
  these modern TLS features cannot silently be reused.
- ZIP integrity is checked when packaging.

No PSP cross-build, PSP-specific socket-callback test, PPSSPP run or hardware run was possible.
The User-Agent change is directly justified by the checked-in config and
browser support policies. ALPN explicitly constrains the negotiated HTTP
protocol. The GitHub post-request stall remains a hypothesis to verify on the
next PSP run: the supplied log proves the old-UA request got no HTTP response,
but cannot prove whether the edge intentionally dropped it or the PSP socket
readiness path missed its response. The next log should confirm whether GitHub
now returns an HTTP status and whether the server selected `http/1.1`.

## Device validation for this milestone

1. Open **GitHub robots.txt** first. It is a tiny plain-text response and
   separates transport/HTTP success from the GitHub application frontend.
2. Open **GitHub**. The log should show `TLS_ALPN selected=http/1.1` (or the
   explicit no-ALPN HTTP/1.1 fallback) followed by an HTTP status line.
3. Open **Reddit robots.txt**, then **Reddit**. The first checks transport and
   static text; the second may still show an application shell because Links
   lacks the modern DOM/runtime. Try Old Reddit only while signed in.
4. Open Google and check whether the browser-update interstitial is gone.
5. Check the BadSSL TLS 1.2-only and TLS 1.3-only entries to ensure both
   protocol versions remain usable; wrong-host and untrusted-root entries
   must still fail.
6. If GitHub still stalls after `SSL_write`, send the log including the new
   `TLS_ALPN` entry and the HTTP status/request lines. That would point beyond
   the old User-Agent and protocol negotiation, into the PSP socket-read
   readiness path or a server-side policy decision.

## Research references

- [GitHub supported browsers](https://docs.github.com/en/get-started/using-github/supported-browsers)
- [Reddit supported browsers](https://support.reddithelp.com/hc/en-us/articles/9826299370644-Reddit-supported-browsers)
- [GitHub SHA-1 in HTTPS sunset (15 September 2026)](https://github.blog/changelog/2026-09-15-sha-1-in-https-on-github-sunset/)
- [GitHub's `github.dev` TLS compatibility test](https://github.blog/changelog/2026-04-20-sunsetting-sha-1-in-https-on-github/)
- [Chrome 158 for Android release (5 November 2026)](https://chromereleases.googleblog.com/2026/11/chrome-for-android-update_0698823948.html)
- [Google Search: upgrade your browser](https://support.google.com/websearch/answer/16515119?hl=en)
- [MDN: User-Agent browser detection pitfalls](https://developer.mozilla.org/en-US/docs/Web/HTTP/Guides/Browser_detection_using_the_user_agent)
- [MDN: reduced User-Agent format](https://developer.mozilla.org/en-US/docs/Web/HTTP/Guides/User-agent_reduction)
