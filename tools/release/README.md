# Links2 PSP

A web browser for the PSP, based on Links 2.1pre23, with TLS 1.3 and a NetFront-style interface. The original PSP port is by Raf.

## Install

1. Copy this folder to `ms0:/PSP/GAME/Links2/` on the memory stick.
2. Start **Links2 PSP** from the Game menu.
3. Connect to Wi-Fi when the browser asks for a connection.

Keep `graphics/` and `.links/` next to `EBOOT.PBP`. `.links/font_data.bin` and `.links/ca_bundle.der` are read at run time.

The browser writes `kirkrng.prx` and `kcall.prx` into the folder it was launched from, and keeps your settings in `.links/`. Diagnostic logging is off in this release. Switch it on under Settings > Logging and it writes `links2.log` there too.

See `LICENSE` and `THIRD_PARTY_NOTICES.md` in this folder.
