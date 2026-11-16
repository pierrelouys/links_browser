# Stability fixes (build 2026-11-15-network-recovery-r6)

Based on `links2.log` from a ~4 minute BBC/GitHub session. Not yet tested on hardware.

## Root causes found
1. **Network buffer exhaustion.** With 10 connections (8/host) `fcntl`/`connect` failed with ENOBUFS (105) / ENOMEM (12), and failures were retried immediately in a tight loop.
2. **TLS worker thread creation failure.** A 48 KiB thread was created per handshake step; later `sceKernelCreateThread` returned `0x80020190` and all HTTPS requests were aborted.
3. **Busy-spin.** `sceNetInetPoll` returns POLLNVAL for every socket; idle sockets re-armed continuously. Combined with ~60k log lines (≈2.6 ms per synchronous write on host0:), the input thread was starved.
4. **Startup error.** `T__N_TEXTS` was 521 on PSP but the English table has 520 entries ("Bad table for language English").

## Changes
- `language.h`: `T__N_TEXTS` is 520 everywhere.
- `connect.c`, `psp_main.c`: one persistent TLS worker thread created at startup; inline-handshake fallback if unavailable. A failed `O_NONBLOCK` setup now fails the attempt.
- `sched.c`, `links.h`: ENOBUFS/ENOMEM/EMFILE/ENFILE park the connection with backoff (300 ms doubling, max 8 tries), lower the connection ceiling (min 2), recover after 20 s quiet.
- `default.c`: PSP defaults max_connections 6, per host 3, receive_timeout 45 s.
- `select.c`: POLLNVAL logging throttled; 2 ms yield when a poll round only has POLLNVAL placeholders.
- `psp_diag.c`: high-frequency tags dropped and writes buffered (8 KiB, 0.5 s flush; ERR/BOOT/MEMORY/TLS_WORKER/SESSION flush immediately). Build with `make DIAG_VERBOSE=1` (defines `LINKS_DIAG_VERBOSE=1`) to restore full logging.
- Error messages: TLS failures now report certificate name mismatch, untrusted CA, expired/not-yet-valid certificate (check the PSP clock), protocol mismatch, or peer close; network errors (buffers exhausted, refused, reset, timeout, unreachable, lost socket) have readable text.

## Layout
Sources are in `src/`, documentation in `docs/`. `third_party/` (wolfSSL archive), `tools/`, runtime data (`graphics/`, `.links/`, `*.cfg`, `dithertable.bin`) and build scripts stay at the root.

## Round 2 (from the r3 log; this is build r4)
- **First connection failing:** the first TLS step on a fresh socket could end in wolfSSL `-308` (socket error). The recv/send callbacks turned errno values that only mean "not ready yet" (ENOTCONN, EINPROGRESS, EALREADY, ENOBUFS, 0/stale errno) into hard errors, and the errno that would have shown the exact value was hidden by the log filter. Now those are retried, errno is cross-checked with `sceNetInetGetErrno()`, real failures log under the always-on `TLS_ERR` tag, and a handshake that still dies on a socket error is retried transparently on a new socket (bounded by `max_tries`) instead of surfacing an error.
- **D-pad:** directions act on press and repeat while held (0.35 s delay, then every 45 ms), including R+direction page keys.
- **Square + analog:** scrolls the page in four directions independent of cursor/links/forms (pixel-accurate, quadratic speed curve, dead zone 24). Tapping Square is still Escape; Escape is suppressed after a scroll. Does nothing while a menu/dialog is open.

## Round 3 (from the r4 log; this is build r5)
- **Bogus "connect completed":** `sceNetInetPoll` reports POLLNVAL for every socket, which the code treats as "writable", so `connected()` ran ~4 ms after `connect()` (impossible RTT) with SO_ERROR still 0. The HTTP request / TLS ClientHello was then sent on a socket that was not connected yet and failed (plain `http://example.com` was retried 3x in 20 ms and failed; TLS ended in -308 or looped). `connected()` now probes the socket and keeps waiting until it is really connected. (r5 used `sceNetInetGetpeername()`; that returns EBADF on these descriptors and a stale errno made every connection wait forever, so r6 uses a `recv(MSG_PEEK)` probe: only ENOTCONN means "not yet", errno is cleared first, and waiting is capped at 3 s.)
- **Handshake spin:** my r4 change retried "transient" errno values forever (300+ steps, 30 s). Consecutive non-EAGAIN transient results are now capped (40) and then fail so the connection is retried on a new socket. The first 16 such events are logged under `TLS_ERR` with errno and stack errno.
- **Graphics glitches (split screen, misplaced areas):** the render thread sampled the virtual framebuffer texture quadrant by quadrant while the main thread scrolled/drew into it, with no locking, and the dirty flag was cleared *after* the frame (losing updates made during it). Now a recursive framebuffer lock covers every drawing operation, mouse redraw and the render thread's quadrant submission, and the dirty flag is cleared before sampling. Analog page scrolling is also limited to ~30 steps/s (each step copies the viewport in uncached memory).
