# Links2 PSP changelog

Newest first. One sentence per version; the version is the timestamp in the release zip name.


## 20261201_131031

The firmware icons now keep their palette indices and are blended with one colour conversion per palette entry instead of per pixel, and every icon the tool bar and button hints use is built once at start-up instead of on first use.

## 20261201_130522

The build name reported at start-up is now simply the date the program was compiled (YYYY-MM-DD) instead of a hardcoded stale string.

## 20261201_132945

Fixed the firmware icons being written with the wrong pixel size (three bytes per pixel instead of the display's two), which scrambled the tool bar and overran the icon buffers.

## 20261201_131548

The tool bar icons and button symbols are now loaded at start-up from the firmware's own flash0:/vsh/resource/htmlviewer.res (decoded in memory, nothing bundled) instead of the hand-drawn ones, with the old pixel icons kept as a fallback when that file cannot be read.

## 20261201_125426

Merged the NetFront-style interface rewrite into the current main: native tool bar, pop-up menus, Bookmarks, History, Settings and Help screens replace the first-pass UI, Circle stops loading on the page (Enter in menus), Square tap is Back in menus, Square + analog or D-pad scrolls, and PSP_LARGE_MEMORY requests the extended memory partition for PSP-2000 and later, on top of the 20261130_055900 network, TLS and renderer work.

## 20261130_055900

Doubled the persistent TLS worker thread's stack from 48 KiB to 96 KiB (wolfSSL is built without small-stack mode, so a handshake with a long RSA/ECC chain may need most of 48 KiB, and a stack overflow would silently corrupt neighbouring memory) and added a stack high-water measurement: the worker paints its unused stack at startup and writes a `TLS_STACK` line after any handshake that raises the peak by 1 KiB or more, or an `OVERFLOW` line if the painted area is reached; built on 20261130_054542.

## 20261130_054542

Fixed the crash that ended a session when one bundled-font glyph failed to decode (libpng "invalid distance too far back"): the glyph decoder had no error recovery point, so libpng's error callback returned into a jump with no valid target. Glyph decoding now unwinds cleanly, glyphs are fetched from `font_data.bin` with one aligned read (instead of one system call per byte), checked for the PNG signature and IEND chunk, retried on a fresh file handle up to three times, and replaced by a blank glyph of the correct width if they still cannot be loaded.

## 20261130_021511

Idle stick samples no longer redraw the cursor or mark the screen dirty (the render thread was rebuilding full frames continuously while idle), the 10 ms controller poll uses the non-blocking `sceCtrlPeekBufferPositive` instead of waiting for vblank, and each frame is submitted as one display list instead of four Start/Finish/Sync cycles (vertex memory is now taken after `StartList()`); built on 20261130_012328 with the busy/idle instrumentation still on by default.

## 20261130_003220

Fixed every connection after the first failing with ENOTCONN and the browser then freezing: the socket poll layer now translates newlib descriptors to native sceNetInet socket ids before calling `sceNetInetPoll()` (they were passed untranslated, so every socket looked permanently ready and `connect()` appeared to finish instantly), connect completion is confirmed with `getpeername()`, and a resolver lookup that never returns is aborted after 10 s.

## 20261130_001958

Fixed the Wi-Fi bootstrap hanging before the system connection manager could connect on real hardware by starting the network stack with the PSPSDK netdialog sample's parameters (32 KB APCTL thread stack at priority 48) instead of `pspSdkInetInit()`'s 5.5 KB stack, moving all text formatting and file writes out of the APCTL event handler, and converting every text file to LF line endings.

## 20261130_002848

Added a NetFront-style browser interface (title bar, address bar, 12-icon tool box with pop-up menus, status/progress bar, busy icon, SSL lock, forward history, full-screen mode, blue theme) and remapped the PSP buttons to match, with the classic Links menu kept under File. Shell scripts under `tools/` and `psplink-run.sh` now use LF line endings and are executable.

## 20261117_084753

Retained the 20261117_074152 connection and utility-UI implementation while adding detailed socket endpoint/errno, APCTL event, terminal-failure, and independent DNS-stall diagnostics without changing connection behavior.

## 20261117_074152

Switched PSP Wi-Fi startup and browser/JavaScript alert and error dialogs to Sony's system utilities, and added passive black-hole diagnostics for stalled requests and repeated fast-DNS TCP failures without changing timeout, retry, or recovery behavior.

## 20261116_123731

Replaced the three 256 KB gamma/dither lookup tables with two shared 64 KB index tables plus tiny per-channel entry arrays (about 650 KB less RAM, bit-identical output, and roughly 1,500 instead of 196,000 `pow()` calls at boot), removed the unused `dithertable.bin`, made dithering default to off in code to match `links.cfg`, and reduced the translation source (`language.inc`, `intl/index.txt`) to English only, with the other languages kept as `intl/*.lng` and listed in `intl/index-all.txt` for re-adding later.
