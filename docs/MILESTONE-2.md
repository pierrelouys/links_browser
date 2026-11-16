# Milestone 2 — HTTPS response-body recovery

## Changes

- Fixed the HTTP receive path to re-arm reads on the descriptor stored in the
  current `read_buffer`. Once a response has arrived, `rb->sock` is the
  authoritative descriptor; `c->sock1` is scheduler/connection state and must
  not be used as a substitute while consuming a response body.
- Fixed wolfSSL callback contexts to store the socket descriptor value, not a
  pointer to `c->sock1`. The old pointer could observe a later reassignment and
  silently redirect encrypted `recv()`/`send()` calls. The TLS creation API now
  takes an `int` descriptor by value, which is encoded as an opaque `uintptr_t`;
  this adds no heap allocation and prevents passing mutable socket state by
  reference in the first place.
- Applied the same descriptor ownership rule when continuing to read response
  headers, while retaining `c->sock1` for the initial read (before `rb->sock`
  has been initialized).
- Added focused diagnostics showing both `rb->sock` and `c->sock1` when a TLS
  body read is armed, to confirm descriptor ownership on the next device run.
- Reduced the shared read allocation from 64,240 to 16,384 bytes. Links already
  incrementally parses larger bodies; this saves approximately 48 KiB per
  active connection without limiting response size.
- Restored visible startup progress on the PSP debug screen: TLS initialization,
  Wi-Fi profile connection, Wi-Fi result, and final network status.
- Throttled repeated stale-`select()` timeout diagnostics exponentially while
  retaining the stale-fd clearing workaround. The supplied log contains more
  than 18,000 `SELECT` lines from repeated idle polling; this was needless
  storage I/O and obscured the useful network events.
- Added grouped HTTPS, HTTP, redirect, and lightweight-page bookmarks to the
  portable `.links/bookmarks.html` package and the `dist` staging rule.

## Run-log findings

- The sample log contains 48 successful TLS handshakes and 60 HTTP 200
  responses. TLS 1.2/1.3 negotiation and certificate-chain validation are
  therefore working for many requests; the initial page's failure is not a
  blanket inability to establish HTTPS connections.
- The initial DuckDuckGo request received HTTP 200 with chunked transfer
  encoding, then stopped making TLS reads while the event loop watched only
  descriptors below fd 4 despite the TLS socket being fd 7. The response-body
  mutable `c->sock1` state was the key defect: body event registration used the
  mutable field, and wolfSSL retained its address as the I/O context. M2 now uses
  `rb->sock` for event registration and an immutable fd value for wolfSSL I/O.
  The next device log should confirm the new `body read pending fd=...
  conn_fd=...` diagnostic and show fd 7 watched.
- Two separate verification failures were wolfSSL error `-322`
  (`DOMAIN_NAME_MISMATCH`). Hostname verification remains enabled; accepting
  mismatched host certificates would be an unsafe workaround.

## Validation / limitations

- `gcc -fsyntax-only -std=gnu89` passed for all eight changed C files using host
  headers plus minimal PSP/wolfSSL declaration stubs where PSPSDK headers are
  unavailable.
- ZIP integrity check passed.
- No PSPDEV compiler or PSP emulator is available here. This is not a claim of
  a successful PSP cross-build or runtime validation; device validation is
  still required.
- PXJS is deferred: its PSP runner uses an 8 MiB heap; the embeddable VM
  defaults to 4 MiB (with a 6 MiB embedding example). The log's roughly 1.1 MiB
  free-memory figure is outside the newlib application heap and does not reveal
  remaining Links heap headroom. Replacing the existing JS interpreter also
  requires DOM/host-API integration. A smaller engine budget must be measured
  before attempting this on PSP-1000.

## Suggested device validation

1. Confirm the boot screen visibly shows TLS initialization, Wi-Fi connection,
   and the final network status before the GU browser starts.
2. Open `Example.com (small static page)` first to check a small HTTPS response.
3. Open `DuckDuckGo Lite` to exercise chunked HTTPS response-body reads.
4. Try `BBC`, `W3C`, and `Wikipedia` for larger pages and multiple resources.
5. Try the BadSSL expired-certificate entry (date-only rejection is disabled),
   then the wrong-host and untrusted-root entries (both must still be rejected).
6. If a page stalls, send the new `links2.log`; the key entries are `TLS_IO arm
   SSL read`, `HTTP body read pending`, and `SELECT maxfd`.
