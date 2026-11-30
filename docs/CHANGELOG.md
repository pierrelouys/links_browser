# Links2 PSP changelog

Newest first. One sentence per version; the version is the timestamp in the release zip name.

## 20261116_123731

Replaced the three 256 KB gamma/dither lookup tables with two shared 64 KB index tables plus tiny per-channel entry arrays (about 650 KB less RAM, bit-identical output, and roughly 1,500 instead of 196,000 `pow()` calls at boot), removed the unused `dithertable.bin`, made dithering default to off in code to match `links.cfg`, and reduced the translation source (`language.inc`, `intl/index.txt`) to English only, with the other languages kept as `intl/*.lng` and listed in `intl/index-all.txt` for re-adding later.
