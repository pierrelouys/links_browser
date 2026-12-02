# Links Browser

Links 2.1pre23 for the PSP, with TLS 1.3, a NetFront-style interface and screen drawing on the Media Engine.

It runs on real hardware: tested on a PSP-1000.

## Where it comes from

[Links](https://links.twibright.com/) is the web browser by Twibright Labs. Raf first ported it to the PSP in 2007, as part of the [PSPRadio](https://sourceforge.net/projects/pspradio/) package. This repository is that old port, brought forward, and it is still Raf's port at the core.

It is still Links 2.1pre23, the version Raf left. The newer Links releases cannot open most modern websites either (Google, Reddit and the like), so the later fixes were not backported.

## What changed

- **TLS 1.2 and 1.3 with wolfSSL 5.9.4.** Links keeps its own HTTP engine and wolfSSL only encrypts the socket stream. SNI, ALPN (HTTP/1.1), RSA-PSS and hostname checking are enabled, and certificate dates are checked against the PSP clock. 119 Mozilla root certificates ship in `.links/ca_bundle.der`.
- **Randomness from KIRK.** The TLS seed comes from the PSP's KIRK hardware, through a small kernel module embedded in the EBOOT (`third_party/kirk-rng/`). This was done more out of curiosity than for any security concern.
- **Screen drawing on the Media Engine.** Blits and fills are queued to the ME, which writes the framebuffer, using [mcid's Media Engine custom core](third_party/psp-media-engine-custom-core/).
- **NetFront-style interface.** Toolbar, pop-up menus, Bookmarks, History, Settings and Help screens. The toolbar icons and button symbols are read from the console's own `flash0:/vsh/resource/htmlviewer.res` at start-up. Access is read-only: nothing is written to the flash and nothing from it is copied or bundled. If the file cannot be read, built-in pixel icons are used instead.

![The DuckDuckGo Lite start page with the address bar at the top and the toolbar at the bottom](docs/img/20261202012424.png)

*The start page, DuckDuckGo Lite. The address bar is at the top, and the toolbar is at the bottom with a label above it naming the selected button ("Home Page" here).*

![bbc.com partly loaded, with the transfer progress in the status bar at the bottom](docs/img/20261202012514.png)

*bbc.com while it loads. The status bar at the bottom shows the transfer: 262 kB of 697 kB received, 6.6 kB/s on average, with a progress bar.*

`docs/CHANGELOG.md` lists every change.

## JavaScript

JavaScript has always been in this browser. It is Links' own interpreter, written by Martin Pergel in 2002 (`src/ipret.c`, `src/builtin.c`, `src/javascript.c`), and it is on by default (`enable_javascript`).

![The Settings screen with Display Images, Tables, Frames, JavaScript and Cookies listed, JavaScript set to On](docs/img/20261202012536.png)

*The Settings screen, opened over the BBC page. JavaScript is On, and so are Display Images, Tables and Frames. Cookies is set to Accept All.*

**Which version:** the grammar is the ECMAScript 3 keyword set (`try`/`catch`/`finally`, `switch`, `with`, `instanceof`, `===`) and nothing newer. There is no `let`, `const`, `class` or arrow function.

**What exists:** `Object`, `Array`, `String`, `Number`, `Math`, `Date`, `window`, `document`, `navigator`, `history`, `screen` and `frames`, plus `document.getElementById`, `setTimeout`, the form, link, image and anchor collections, `location`, cookies, `alert`, `confirm` and `document.write`. It is the scripting of a 2002 page: reading and validating forms, rollovers, redirects.

**What does not exist** (none of these appear in the interpreter's built-in tables): `XMLHttpRequest`, `fetch`, `Promise`, `JSON`, `setInterval`, `addEventListener`, `querySelector`, `getElementsByTagName`, `createElement`, `appendChild`, `innerHTML` and `Array.prototype.forEach`, `map` and `filter`. A script cannot request data, cannot build or change page content, and cannot react to events other than through the old inline handlers. The first unsupported call or newer syntax stops the script.

That is why the sites people most want still do not work:

- **Google** has required JavaScript to return search results since January 2025 ([TechCrunch](https://techcrunch.com/2025/01/17/google-begins-requiring-javascript-for-google-search)).
- **archive.org** does not work.
- **Reddit** completes the TLS 1.3 handshake and returns HTTP 200 with a body of only 8,406 bytes. That is a frontend shell for scripts to fill in, not the page, and the scripts need APIs the interpreter lacks (`docs/MILESTONE-3.md` has the log).

For the same reason the PSP's default user agent is a reduced Chrome 158 mobile string (`src/psp_browser_compat.h`): it only gets servers to send something other than a "your browser is too old" page, and adds none of the missing APIs.

Also not supported: gzip and Brotli. The browser asks for `Accept-Encoding: identity`.

## Building

You need the [PSPDEV toolchain](https://pspdev.github.io/), CMake (for the Media Engine core), `make` and `xxd`. Everything else, including the wolfSSL source, is in the repository; the build downloads nothing.

```sh
./build.sh            # EBOOT.PBP
./build.sh release    # LINKS_BROWSER_YYYYMMDD/, release build
./build.sh all        # debug-aid build, LINKS_BROWSER_YYYYMMDD/, then PSPLink
./build.sh clean
```

`make` still works directly.

- `release` builds without the debug aids (`PERF=0`, `DIAG_VERBOSE=0`) and writes the install tree to `LINKS_BROWSER_YYYYMMDD/` (today's date; older dated folders are deleted): `EBOOT.PBP`, `graphics/`, `.links/`, README, LICENSE and the third-party notices. Copy it to `ms0:/PSP/GAME/Links2/`.
- `all` builds with `PERF=1 DIAG_VERBOSE=1`, writes the same folder, then runs `tools/psplink/run.sh`.
- The PRX is for PSPLink only. It is never in `LINKS_BROWSER_YYYYMMDD/` and is staged in `dist/psplink/`.

### PSPLink

With PSPLink already running on the PSP, `./build.sh all` stages `Links2.prx` in `dist/psplink/` (that folder is `host0:/`), launches it and follows `links2.log`. `tools/psplink/` has a udev rule and WSL2 USB helpers.

## Runtime files

- `.links/`: settings, bookmarks, `font_data.bin` and `ca_bundle.der`. To refresh the root certificates, replace `ca_bundle.der` and the metadata in `src/ca_bundle.h`; see `docs/TLS.md`.
- `graphics/`: the on-screen keyboard images, from [Danzeff](https://github.com/PSP-Archive/Danzeff) by Dave Leaver ("danzel").
- `links2.log`: diagnostics, written next to the EBOOT. The release starts with logging off (`logging 0` in its `.links/links.cfg`); switch it on under Settings > Logging.
- `kirkrng.prx` and `kcall.prx`: helper modules extracted from the EBOOT at start-up.

## Licence

Links and Raf's port are GPL (version 2 or later); wolfSSL is GPL version 3, so the combined binary is distributed under GPL version 3 terms. Raf's copyright is recorded in `LICENSE`, alongside the Links authors'. See also `THIRD_PARTY_NOTICES.md`.
