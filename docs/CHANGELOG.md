# Links2 PSP changelog

Newest first. One sentence per version; the version is the timestamp in the release zip name.


## 20261117_084753

Retained the 20261117_074152 connection and utility-UI implementation while adding detailed socket endpoint/errno, APCTL event, terminal-failure, and independent DNS-stall diagnostics without changing connection behavior.

## 20261117_074152

Switched PSP Wi-Fi startup and browser/JavaScript alert and error dialogs to Sony's system utilities, and added passive black-hole diagnostics for stalled requests and repeated fast-DNS TCP failures without changing timeout, retry, or recovery behavior.

## 20261116_123731

Replaced the three 256 KB gamma/dither lookup tables with two shared 64 KB index tables plus tiny per-channel entry arrays (about 650 KB less RAM, bit-identical output, and roughly 1,500 instead of 196,000 `pow()` calls at boot), removed the unused `dithertable.bin`, made dithering default to off in code to match `links.cfg`, and reduced the translation source (`language.inc`, `intl/index.txt`) to English only, with the other languages kept as `intl/*.lng` and listed in `intl/index-all.txt` for re-adding later.
