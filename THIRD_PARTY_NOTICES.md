# Third-party notices

Links2 PSP bundles or links the following. Licence texts are in the named locations.

| Component | Where | Licence |
|---|---|---|
| Links 2.1pre23, by Mikulas Patocka, Karel "Clock" Kulhavy, Petr "Brain" Kulhavy, Martin "PerM" Pergel and others (Twibright Labs) | `src/` | GNU GPL, version 2 or later (see `LICENSE`) |
| The original PSP port of Links, by Raf (2007, part of PSPRadio) | `src/psp*`, `src/psp/` | GNU GPL, as Links |
| wolfSSL 5.9.4-stable | `third_party/sources/wolfssl-5.9.4-stable.tar.gz`, linked statically | GNU GPL version 3 (or a commercial licence from wolfSSL). The archive contains its `COPYING` and `LICENSING` |
| PSP Media Engine Custom Core, (c) 2025 m-c/d | `third_party/psp-media-engine-custom-core/` | MIT (`third_party/psp-media-engine-custom-core/LICENSE.md`) |
| KIRK randomness helper, derived from the kirk-trng sample, (c) 2026 m-c/d | `third_party/kirk-rng/`, `src/psp_kirk.c` | MIT |
| Danzeff on-screen keyboard, by Dave Leaver ("danzel") | `src/psp/danzeff/`, key images in `graphics/` | BSD, as stated in `danzeff.h`. Archived at https://github.com/PSP-Archive/Danzeff |
| Mozilla root certificates (119, from the `certifi` bundle dated 20 May 2026) | `.links/ca_bundle.der` | Mozilla Public License 2.0 |
| libpng, libjpeg, zlib | linked from the PSPSDK/PSPDEV ports | their own licences |
| Bundled font glyphs | `.links/font_data.bin` | It came with Raf's PSP port and may have shipped with Links itself. Its origin and licence are not recorded in this repository |

Not bundled:

- The toolbar icons and button symbols are read at run time from the console's own `flash0:/vsh/resource/htmlviewer.res`. Nothing from it is copied into this repository or the release.
- PSPLink and the PSPSDK toolchain are build/debug tools and are not distributed.

Note: Links allows GPL version 2 or later and wolfSSL is GPL version 3, so a binary linking both is distributed under GPL version 3 terms.
