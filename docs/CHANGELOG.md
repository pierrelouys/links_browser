# Links2 PSP changelog

Newest first. One sentence per version; the version is the timestamp in the release zip name.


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
