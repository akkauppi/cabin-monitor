# Third-party notices and redistribution review

The root MIT license covers original Cabin Monitor work, including the fictional
floor plan in `examples/generic-cabin.svg`. It does not relicense dependencies or
adapted vendor material. The copyright-holder placeholder in `LICENSE` must be
replaced by the owner before publication. Review all release artifacts; do not
ship private configuration or credentials.

## Firmware

| Component                                  | Version / source                                                                                                                                                                                                                                 | License and handling                                                                                                                                                                                     |
| ------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Waveshare ST7305 initialization/addressing | [`ESP32-S3-RLCD-4.2` commit `eb1f63427d735a22b9c30e22fa63ebddae1834d3`](https://github.com/waveshareteam/ESP32-S3-RLCD-4.2/tree/eb1f63427d735a22b9c30e22fa63ebddae1834d3), `02_Example/ESP-IDF/11_U8G2_Test/components/port_bsp/display_bsp.cpp` | Apache-2.0. Modified C port in `firmware/components/cabin_board/board.c`; retained full license and origin/modification notice in `firmware/licenses/Waveshare-Apache-2.0.txt` and component `NOTICE`.   |
| ESP-IDF                                    | [`v5.5.2`, commit `30aaf64524299d3bde422ca9a2848090d1bc5d0f`](https://github.com/espressif/esp-idf/tree/30aaf64524299d3bde422ca9a2848090d1bc5d0f)                                                                                                | Apache-2.0 for ESP-IDF original code; bundled components have their own licenses. SDK remains an external pinned build dependency. Preserve SDK/component notices with distributed binaries.             |
| NimBLE in ESP-IDF                          | SDK-pinned component                                                                                                                                                                                                                             | Apache-2.0 upstream; uses the IDF-pinned source. Review full SDK dependency notices for release.                                                                                                         |
| Small local display font                   | Original project source                                                                                                                                                                                                                          | No Waveshare, U8g2, LVGL, or other font data copied. Its actual character coverage is documented in hardware validation.                                                                                 |
| Wi-Fi QR encoder                           | [Project Nayuki v1.8.0, commit `720f62bddb7226106071d4728c292cb1df519ceb`](https://github.com/nayuki/QR-Code-generator/tree/720f62bddb7226106071d4728c292cb1df519ceb/c)                                                                          | MIT. Unmodified `qrcodegen.c` and `qrcodegen.h` in `firmware/components/cabin_setup_qr`; original bounded setup adapter alongside them. Full license and source notice are included in preview packages. |

No voice-assistant application, SensorLib, LVGL, U8g2, vendor bitmap font, audio
sample or icon pack is bundled. The vendor driver port is explicitly identified
as modified; upstream repository licensing is not a blanket permission to copy
unreviewed bundled libraries.

## Browser and backend

Exact npm versions, tarball integrity hashes and transitive dependencies are
recorded in `package-lock.json`. The installed package's own license file is
authoritative; package metadata alone is an audit aid.

| Package                                                                         | Declared license                                       | Use                                                                                                   |
| ------------------------------------------------------------------------------- | ------------------------------------------------------ | ----------------------------------------------------------------------------------------------------- |
| [Svelte](https://github.com/sveltejs/svelte/blob/main/LICENSE.md)               | MIT                                                    | Client-rendered interface                                                                             |
| [Vite](https://github.com/vitejs/vite/blob/main/LICENSE) and Svelte Vite plugin | MIT                                                    | Build tooling                                                                                         |
| [jose](https://github.com/panva/jose/blob/main/LICENSE.md)                      | MIT                                                    | Access JWT verification                                                                               |
| [Zod](https://github.com/colinhacks/zod/blob/main/LICENSE)                      | MIT                                                    | Bounded shared protocol validation                                                                    |
| TypeScript                                                                      | Apache-2.0                                             | Type checking                                                                                         |
| Wrangler, Miniflare, workerd, Workers types                                     | Apache-2.0 where declared in locked packages           | Cloudflare build/local runtime tooling; constituent dependencies retain their licenses                |
| Playwright                                                                      | Apache-2.0                                             | Browser testing; downloaded browser binaries are test tools and are not shipped as application assets |
| esbuild, tsx, Prettier and plugins                                              | As individually declared in the lockfile, normally MIT | Build, test and formatting tooling                                                                    |

`npm run licenses` writes a complete versioned-package inventory under
`.local/dependency-licenses.json` and fails on missing or unreviewed license
expressions. Optional packages for other platforms use exact published version,
license and tarball-integrity records in `tools/license-review.json`, verified
against the npm registry on 2026-10-02. A changed version/integrity requires a new
review. The permissive runtime allowlist is not broadened for build dependencies.

Two tool-only exception families are present in the actual locked dependency
tree. [Lightning CSS](https://github.com/parcel-bundler/lightningcss/blob/master/LICENSE)
1.33.0 and its native platform packages declare MPL-2.0 and are Vite build tools.
`@img/sharp-libvips-*` 1.3.1 declares LGPL-3.0-or-later; `@img/sharp-wasm32`
0.35.2 declares `Apache-2.0 AND LGPL-3.0-or-later AND MIT`; the three
`@img/sharp-win32-*` 0.35.2 packages declare `Apache-2.0 AND LGPL-3.0-or-later`.
They are image-processing
tools pulled in by the Cloudflare local/deployment toolchain; they are not used
by the application Worker, browser or firmware. See the [sharp licensing notice](https://sharp.pixelplumbing.com/#licensing)
and each installed binary package's license text. These packages retain their
own terms and are not described as MIT or permissive.

Exceptions are restricted to the reviewed exact package, version and integrity
and must remain `dev` dependencies. Public application/firmware candidate
artifacts exclude `node_modules`, local runtime binaries and build-tool archives.
Redistributing those tools, modifying them, or importing them into the product
requires a separate source/notice compliance review. Merely using a build tool
does not copy its implementation into the generated application; verify the
actual bundles before release. A future dependency outside this review fails
the checker. Keep license banners and applicable upstream notices in distributed
application code.

No chart library is shipped yet. Select and audit a maintained permissively
licensed chart dependency when history charts are implemented in M3. Browser
fonts use the user's system fonts; no third-party font or icon asset is hosted.

## Release gate

Local metadata audit and dependency-vulnerability checks are recorded in
`docs/validation.md`; they do not establish a completed legal review of an
ESP-IDF-linked binary. Before publishing generic firmware, include all applicable
SDK and linked-component license/notice files, the vendor notice above, the MIT
notice for original code, the exact SDK commit and build inputs, and checksums.
The artifact workflow builds review candidates without publishing a release.
