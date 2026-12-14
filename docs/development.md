# Development

## Building

Docker only; nothing is installed on the machine. `library/borealis` is a git submodule (xfangfang/borealis);
`scripts/build.sh` fetches it on the first build and applies `patches/borealis.patch` once: the emulator build's font
switch, layout batches (`View::beginLayoutBatch`, used by `ui::LayoutBatch`: one layout for many changed views instead
of one each) and `View::registerXMLAttributes` (used by `ui::PlainViews`: views built in code skip the hundred XML
attribute registrations that were most of their cost). After editing `library/borealis`, regenerate the patch with
`git -C library/borealis diff > patches/borealis.patch`.

```sh
scripts/build.sh desktop          # build/portzone, Linux (runs under WSLg on Windows)
scripts/build.sh switch           # build_switch/portzone.nro
scripts/build.sh switch-emulator  # build_switch_emu/portzone.nro, for Ryujinx without firmware
scripts/build.sh switch2          # build_switch2/portzone-switch2.nro, for a Switch 2 under kaiHEN
```

The emulator build skips the system fonts (Ryujinx has none without firmware), so text is Inter only and the button
symbols in the bottom bar are boxes, and it sends its log (borealis, debug level) to Ryujinx's console. It is for
testing; release the normal Switch build. The font switch lives in `library/borealis` (`BOREALIS_NO_SHARED_FONTS` in
`switch_font.cpp` and `switch_wrapper.c`).

### Switch 2

The Switch 2 build runs under [kaiHEN](https://github.com/ouncebrew/kaihen) (ounce-hbloader and ounce-hbmenu). It is
built with libounce (kaiHEN's libnx for Switch 2) and draws with OpenGL ES 3 on OunceVK's EGL, the way
[SwitchNOW](https://github.com/davidkalil10/Switch2NOW)'s borealis does; the Switch build is unchanged (libnx, GLFW,
desktop GL on Mesa). The image, `portzone-switch2-build` from `docker/switch2.Dockerfile`, is devkitPro's
`devkita64:20260219` with devkitA64 updated and the Switch 2 devkit installed by
[ounce-devkit](https://github.com/ouncebrew/ounce-devkit)'s `install.sh` at a pinned commit; the packages come from
the `[ounce]` pacman repository as they are on the day the image is built (`docker image rm portzone-switch2-build` to
get newer ones: ounce-hbmenu warns about programs built with an older devkit). CMake gets libounce's toolchain
(`$DEVKITPRO/libounce/cmake/Switch2.cmake`), and everything Switch 2 is behind it: `NINTENDO_SWITCH2` in CMake,
`__SWITCH2__` in code (in borealis: `toolchain.cmake`, `library/CMakeLists.txt`, `switch_video.{hpp,cpp}`,
`switch_platform.{hpp,cpp}`). In the app, a Switch 2 build installs ports' Switch 2 builds (About has no console
choice) and updates itself only to a release's `portzone-switch2.nro`.

`scripts/build.sh switch2` ends with `scripts/check-switch2-nro.py`, which checks what can be checked without a Switch
2: libounce's OUN0 mark after MOD0 (platform 2, version 1; ounce-hbmenu warns about an .nro without it), the icon and
NACP, and that the link map has libounce and OunceVK and nothing from libnx, Switch 1 Mesa, GLFW or deko3d. No
emulator runs kaiHEN homebrew, so whether it starts, draws and reaches the network is only known on a Switch 2
(firmware 23.0.1 with kaiHEN). The .nro is about twice the Switch one (OunceVK is linked in statically).

### HOME-menu forwarders

Switch 1 builds compile the pinned loader sources in `third_party/forwarder/` to NSO and NPDM with devkitPro
`elf2nso` and `npdmtool`, then embed them as assembler data. `src/forwarder/` builds the program/control/meta NCAs;
`src/forwarder.cpp` performs SD-content installation, collision checks, NS registration and owned removal.
`third_party/forwarder/NOTICE` records the Sphaira/nx-hbloader provenance and licenses. No `prod.keys` reader or
general-purpose game installer is included. Switch 2 and desktop exclude the libnx backend.

Ownership records in `config/portzone/forwarders/` are written and committed before storage mutation. Success is
recorded only after content, metadata and HOME-menu registration; interrupted transactions remain recoverable.
Removal verifies the recorded title/content IDs before deleting anything. Hardware proof must include creation,
launch and removal of an isolated test title, not an existing user's shortcut.
The pre-mutation JSON journal stays immutable: SD rename cannot replace an existing file. An empty,
content-generation-specific completion marker records success; removal clears the marker and journal together.

External recognition is separate from ownership. NS/NCM identity and resolver paths must agree before inspecting
a single-base, single-program title. `src/forwarder/program_reader.cpp` reads its registered NCA through the
content-storage filesystem, decrypts the header with the existing SPL-derived key, and checks IVFC pages before
reading plaintext `nextNroPath`/`nextArgv`. Return/redirection markers are not permanent matches. The bounded
reader does not copy whole archives or require downloaded keys. Names are display labels, never match criteria.
`cache/recognized-shortcuts.json` avoids reopening unchanged content; it never authorizes deletion. External
launches inspect the installed target again rather than trusting the cache.

`launch::request` and `launch::requestForwarder` stop HTTP work and join workers before leaving the UI;
`launch::shutdownWorkers` records the result so main does not repeat that shutdown. A failed preparation closes
with an explicit error rather than silently changing launch modes.
NRO handoffs use `envSetNextLoad` after teardown, including update restart. Registered-title requests use
`appletRequestLaunchApplication` while the current window still has foreground rights, then enable libnx's full
application-exit mode (`__nx_applet_exit_mode = 1`) and quit. That mode performs the HOS self-exit handshake;
a raw `svcExitProcess` skips it. Ownership is rechecked before requesting the title. The API supports application
mode and library-applet mode on firmware 5.0.0+; creation itself remains restricted to full-memory mode.

Run `scripts/check-achievements.sh` with the desktop build image available to check the real reader against an
isolated temporary SD card: ID zero and integer boundaries, both unlock formats, all locale mappings and fallback
text. The runner removes its fixtures and does not change the checkout or the user's SD files.
`scripts/check-shortcut-settings.sh` checks legacy defaults, supported address-space/core combinations across
save/reload, and invalid numeric or string values that must not enable unintended shortcut settings.
`scripts/check-installed-console.sh` checks shared NRO paths and manual installation records against both console
selections. Unsupported variants do not enter Installed; dual-console ports remain eligible.
`scripts/check-forwarder-target.sh` checks exact argument snapshots, name-independent SD-path matching, loader
syntax and malformed/oversized fields.

## Running on a PC

In your browser, which works even when WSL cannot open Linux windows:

```sh
scripts/run-browser.sh
```

then open `http://localhost:6080/vnc.html?autoconnect=1&resize=scale` in Windows. As a Linux window (needs a working
WSLg; when WSLg's compositor crashes, the app crashes with it):

```sh
scripts/run-desktop.sh
```

Both read `store/ports.json` and `store/manifests.json` (run `store/scripts/build_store.py` after changing an install
file), with `./sdmc` standing in for the SD card. Keyboard: arrows move, Enter is A, Escape is B, X and Y are
themselves.
Options:

| | |
|---|---|
| `--index URL\|FILE` | `ports.json` to read (default: the store on GitHub) |
| `--sd FOLDER` | the SD card (default `./sdmc`; `sdmc:/` on a Switch) |
| `--drafts FOLDER` | `<id>.json` install files read before the store's, to try one before its pull request |
| `--console switch\|switch2` | the console to act as, for testing `runs_on` (PC builds only) |
| `--update-repo OWNER/REPO`, `--self FILE.nro` | where PortZone's own updates come from, and the file they replace |

Screenshots of every screen are in `docs/screenshots/`.

## Releasing

Set the version in `CMakeLists.txt` (`VERSION_MAJOR`/`MINOR`/`ALTER`; the first release is 0.1.0), build the Switch
and Switch 2 `.nro`s, and publish a GitHub release tagged `v<version>` with `build_switch/portzone.nro` and
`build_switch2/portzone-switch2.nro` attached under those names. Copies of PortZone already out there offer it as an
update: Switch copies take `portzone.nro`, Switch 2 copies only `portzone-switch2.nro`. Mark test builds as
prereleases: they are not offered.

## The store

No server: the store is static files in `store/`, and every build is downloaded from the port's own GitHub release.

```text
store/ports.json                   every listed port (added from "Add a port" issues, see CONTRIBUTING.md)
store/schema/ports.schema.json     one ports.json entry
store/schema/portzone.schema.json  one install file (guide: docs/portzone-json.md)
store/ports/<id>.json              each port's install file, in the portzone.json format
store/manifests.json               generated: every install file, the SteamGridDB fallback icons and each port's dates; do not edit
store/sphaira.json                 generated for Sphaira; do not edit
store/art.json                     which SteamGridDB game each port is (written by the build; reviewable by hand)
store/scripts/build_store.py       checks the store, writes the generated files and art.json
```

- **PortZone** reads `store/ports.json` and `store/manifests.json` at start: two requests, whatever the number of
  ports. `manifests.json` holds every install file from `store/ports/`. Opening a game's page re-reads that port's
  `store/ports/<id>.json` from the store (raw GitHub, beside `ports.json`) and rebuilds the page if it changed, so a
  merged fix reaches players within minutes. A port's own repository is never read for it. A port with no install
  file is installed by hand from its release files, with its README beside it. Release lists come from the GitHub API
  when a port's page opens, and at start for the ports PortZone installed.
  `manifests.json`'s `"dates"` (port id -> `added`, `updated`, Unix time) feed Browse's "Recently added" and "Recently
  updated" sorts. `added` is when a build first saw the port (kept from the previous `manifests.json`, so it isn't
  rewritten); `updated` is the publication time of the port's newest stable release (any release when none is
  stable), read with the other release checks by `--installs-out` and kept as it was when GitHub doesn't answer.
- **Sphaira** reads `store/sphaira.json` as a store source:
  `https://raw.githubusercontent.com/JohnUzoka/portzone-nx/main/store/sphaira.json`. It has every port whose
  install Sphaira can do.
- `.github/workflows/store.yml` rebuilds the generated files and `art.json` on store changes and once a day;
  pull requests run `build_store.py --check`. Its daily run also checks each install file against its port's newest
  release (`--installs-out`, with `GITHUB_TOKEN`) and keeps the ones that no longer match in one open issue, "Store
  installs to fix" (label `store-installs`): Switch files renamed in the newest release, or no release PortZone can
  install. A newest release with no Switch build at all isn't listed, since PortZone installs the newest one that has
  it. Beside it, "Store icons to review" (below). main takes changes only by pull
  request (a ruleset, no approval required), so the workflow pushes its build to the `store-bot` branch and merges its
  own pull request from there. This needs the repository setting "Allow GitHub Actions to create and approve pull
  requests".
- **Fallback icons**: for ports with no icon of their own, the build matches the title to a SteamGridDB game and puts
  its icon (or, for a game with none, its best square cover) in `manifests.json`'s `"art"`; `art.json` records each
  match (`auto`, `review` when unsure, `reviewed` or `none` when a person settled it; see CONTRIBUTING.md). A match is
  `auto` when a result has the same name, the same name give or take edition words (HD, Classic, Deluxe, To Go!,
  Mobile...) or a maker's name in front ("Tom Clancy's"), or a near-identical name with the same numbers. Same-named
  games are told apart by a year in the title's parentheses, the port's original platform's years, then the most
  icons. The API key is the repository secret `SGDB_API_KEY`, given only to the workflow's Build step; never print or
  commit it. Locally:
  `SGDB_API_KEY="$(cat ~/.config/portzone-local/sgdb_key)" python3 store/scripts/build_store.py --review-out /tmp/art-review.md`.
  Without the key the build skips the lookups and uses `art.json` as it is. Unsure matches are kept in one open issue,
  "Store icons to review" (label `store-icons`), which the workflow closes when none are left.

## On the SD card

It is one `.nro`: everything it needs is in its romfs, including copies of `store/ports.json` and
`store/manifests.json` from build time (used while the store can't be reached) and the upload page
(`resources/web/index.html`). It writes to `sdmc:/config/portzone/` (`settings.json`; `cache/` with the store files
and icons/banners for offline use; `installed/`, one record per port PortZone installed; `tmp/`), to the folders
ports install into, and, when the player sends or moves game files, to the ports' game folders.

## Code

```text
src/config.*       arguments, SD paths
src/http.*         libcurl
src/catalog.*      ports.json + each install file (--drafts folder, store, offline cache)
src/model.*        portzone.json parsing
src/files.*        finding the player's files (case-insensitive, *, folders), moving files
src/github.*       releases and README
src/installer.*    download, SHA-256 check, .nro/.zip install, install records, removal
src/markdown.*     README to plain text blocks
src/images.*       icons and banners, cached on the SD card for a week
src/settings.*     theme, list view, start-up checks, test builds; saved in settings.json
src/state.*        what is on the SD card for a port: installed, files present
src/update.*       PortZone's own updates from its GitHub releases
src/port_updates.* new releases of the games PortZone installed (the start-up check)
src/achievements.* rexglue ports' achievements on the SD card (names.toml, <TitleID>.toml)
src/threads.*      background threads (libnx has no std::thread::detach)
src/matcher.*      which port input offered files meet, and where each goes
src/gamefiles.*    searching the SD card for game files, moving them into place
src/transfer.*     the upload server behind Send from phone or PC (HTTP API in transfer.hpp)
src/ui/            borealis screens
library/borealis   xfangfang/borealis (UI)
third_party/       nlohmann/json, miniz, PicoSHA2, toml++
resources/         logo, fonts, icons, CA bundle for the Switch, i18n/ (app text), web/ (the upload page)
```

- `resources/icon/portzone.svg` is the logo; `icon.png` (app header) and `icon.jpg` (homebrew menu, 256x256 JPEG) are
  rendered from it with `rsvg-convert`.
- `resources/font/font.ttf` is [Inter](https://rsms.me/inter/) 4.1 Regular (OFL, `Inter-LICENSE.txt`) with its
  private-use code points removed: the Switch draws its button symbols from those code points, and Inter's own glyphs
  there replaced them.
- On a PC, the console-style fallback fonts come from borealis' own copy at build time; they are not part of
  PortZone's resources, and the Switch build uses the system's.
- App text is in `resources/i18n/<language>/portzone.json` (`"portzone/browse/search"_i18n`, or
  `brls::getStr(key, args...)` with `{0}`-style placeholders), English in `en-US/`; `hints.json` and `scroll.json`
  translate borealis' own footer. A missing key falls back to English. `src/languages.cpp` picks the language before
  borealis starts (the console's, mapped to a translation: `es-419` to `es`, `zh-CN` to `zh-Hans`; or the choice in
  About). The upload page carries its own dictionary for the same languages and follows the browser.
  Adding a language: a folder of the three files, and an entry in `languages()`.
- `std::filesystem::copy_file` can't copy on the Switch, and Horizon's rename doesn't replace a file: use `moveFile` in
  `files.hpp`.
