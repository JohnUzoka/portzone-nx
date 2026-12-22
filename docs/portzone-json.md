# Install files: how PortZone installs a port

PortZone lists every port in its store, with or without help from the porter. An install file in the store turns a
port from **Manual** (PortZone shows its README and release files; the player picks where things go) into **Easy
Setup** or **Build on PC**. This page is the reference for that file, for porters and anyone who writes or fixes one.

| Without an install file | With one |
|---|---|
| The player reads the README and picks a release file and a folder | One **Install** button that puts the release where it belongs, and **Update** when a new one is published |
| The player works out which of their files go where | A checklist of what they must bring, with Found / Missing for each file, and the folder layout |
| Files are sent or moved by hand | Players drop their files (even a whole drive's worth) on PortZone's upload page or anywhere on the SD card; PortZone puts each where the file says |
| Generic description and the owner's avatar | The port's description, icon and banner; its system tag in Browse's filter |
| | The port in Sphaira's store too, when Sphaira can do its install |

Which of the kinds a port is comes from this file alone:

| Kind | When | Download button |
|---|---|---|
| **Manual** | No install file | The player picks one of the release files |
| **Easy Setup** | An install file without a PC step | **Install** for the release files `install.steps` names |
| **Prepare on PC** | `game_data.prepare.where: "pc"` and `install.steps` | **Install** for the `.nro`; the player makes the game files on a PC |
| **Build on PC** | `game_data.prepare.where: "pc"`, no `install.steps` | None: the PC tool makes everything, `.nro` included |

A separate Switch 2 build (its own release file, folder or `.nro`) goes in a **`switch2`** block: on a Switch 2, each
key there (`install`, `game_data`, `launch`, `steps`) replaces the top-level one, and `platform.runs_on` lists both
consoles. Players set which console they have in PortZone's About tab.

## Where it goes

- One file per port, `store/ports/<id>.json` in this repository, where `<id>` is the port's `id` in
  [`store/ports.json`](../store/ports.json). It is in the `portzone.json` format described here.
- Nothing goes in the port's own repository. A `portzone.json` there is ignored.
- Images it names (`icon`, `banner`) are paths in the port's repository, read from its default branch. The schema
  allows only such paths (no URLs): a PNG or JPEG, no leading `/`, no `..`.
- The port's releases stay as they are: PortZone downloads the release files the install file names from GitHub
  Releases.

```text
portzone-nx/store/ports/<id>.json   <- the install file

the port's repository:
  res/switch/icon.jpg               <- "icon": "res/switch/icon.jpg"
  docs/banner.jpg                   <- "banner": "docs/banner.jpg"
```

## Changing one

- **Pull request** to `store/ports/<id>.json`. Without write access to this repository, fork it; GitHub's edit
  button on the file does that for you. Pull requests run the store's check.
- **The "Add a port" form**
  ([open an issue](https://github.com/JohnUzoka/portzone-nx/issues/new?template=add-port.yml)) for a port not yet
  listed, or a reply on the port's issue: the store writes the file.

Once merged, a game's page in PortZone picks up the change the next time a player opens it (it re-reads the file from
the store), and the store's rebuild puts it in every list. Every day the store checks each install file against its
port's newest release and lists the ones that no longer match (a renamed release file, say) in one open issue, "Store
installs to fix".

## Layout

```text
store/ports/<id>.json
├─ format: 1
├─ description, icon, banner, platform   how the port looks in the store
├─ release                               optional: allow prereleases
├─ install                               what to do with your release files, and where the .nro ends up
│   ├─ binary
│   └─ steps[]                           unzip or copy, one release file each
├─ launch                                full memory, notes for starting it
├─ game_data                             what the player brings, and where it goes
│   ├─ dir                               the game folder; every path below is relative to it
│   ├─ inputs[]                          things the player brings
│   │   └─ options[]                     alternative ways to bring them
│   │       └─ files[]                   files and folders, with optional size, sha256, match, markers
│   ├─ prepare                           a conversion on first start, or on a PC first
│   └─ generated[]                       what the port creates itself (settings, saves, logs)
└─ steps[]                               the instructions, one action each
```

The full reference with every field is the schema,
[`store/schema/portzone.schema.json`](../store/schema/portzone.schema.json). Put its URL in `$schema` and most editors
check your file as you type.

## Template

Start from this and delete what doesn't apply:

```json
{
  "$schema": "https://raw.githubusercontent.com/JohnUzoka/portzone-nx/main/store/schema/portzone.schema.json",
  "format": 1,
  "description": "<What it is and how it was made>. Needs your own <exactly what the player must own>.",
  "icon": "res/switch/icon.jpg",
  "banner": "docs/banner.jpg",
  "platform": { "original": "<Xbox 360, 3DS, PC, Source...>", "runs_on": ["switch"] },
  "install": {
    "binary": "sdmc:/switch/<folder>/<game>.nro",
    "steps": [{ "asset": "<end of the release file's name, like -switch.zip>", "unzip": "sdmc:/" }]
  },
  "launch": { "full_memory": true, "notes": ["<anything about starting it>"] },
  "game_data": {
    "dir": "sdmc:/switch/<folder>",
    "inputs": [
      {
        "id": "game",
        "label": "<what the player brings, with the versions that work>",
        "options": [
          { "label": "<one way to provide it>", "files": [{ "path": "<file or *.ext>", "note": "<what it is>" }] }
        ]
      }
    ],
    "prepare": {
      "where": "switch",
      "summary": "<what the first start does with the files>",
      "done": ["<a file the conversion leaves>"]
    },
    "generated": [{ "path": "<file or folder/>", "note": "<what the port writes there>" }]
  },
  "steps": ["<one action per step, in order>"]
}
```

## Examples

Real install files, each a different kind of port:

| Port | Shows |
|---|---|
| [`haloce-nx`](../store/ports/haloce-nx.json) | A disc image (`.iso` or `.xiso` as options), an optional folder of maps (`match`), extraction on first start (`prepare.where: "switch"`), many `generated` folders |
| [`triaevum`](../store/ports/triaevum.json) | A cartridge dump or its extracted files, an optional texture pack found by a marker, a file the game can also download itself |
| [`sa2-nx`](../store/ports/sa2-nx.json) | A web installer on a PC (`prepare.where: "pc"` with `tool`), a single `.nro` copied into place |
| [`nfsmw-nx`](../store/ports/nfsmw-nx.json) | A PC installer that builds everything, including the `.nro` (no `install.steps`), a disc folder found by `markers` |
| [`terraria`](../store/ports/terraria.json) | A PC build whose output spans `switch/` and `mono/`: `game_data.dir` is the card's root (`"sdmc:/"`), no `install.steps` |

## Fields

### How the port looks

- **`description`**: one or two sentences, at most 511 characters: `<what it is: the game, and how it was made
  (decompilation, recompilation, source port)>. Needs your own <exactly what the player must own>.` Plain and factual;
  no "amazing", emoji or version numbers; don't start with the title. Example: `Sonic Adventure 2 (Xbox Live Arcade)
  recompiled to run natively at 60 FPS. Needs your own Xbox 360 copy, converted on a PC.`
- **`icon`**: square PNG or JPEG, 256x256 or larger, at most 1 MB. Most ports already have one for their `.nro`.
  Without one PortZone shows the store's fallback icon from SteamGridDB, else the owner's GitHub avatar; an install
  file's `icon` always replaces the store's fallback.
- **`banner`**: PNG or JPEG, 16:9 (1280x720) is best, at most 2 MB, across the top of the port's page; a wider or
  taller one is cropped from its middle. A screenshot of the game running on a Switch works well, and so does the
  port's own artwork, even with the game's logo, when its repository already publishes it. It must not suggest that a
  company endorses the port.
- **`platform.original`**: what the port was made from, from the schema's list: the system the game came out on
  (`N64`, `3DS`, `Xbox 360`...), `PC`, or `Source` when the game's own source code is the starting point. For a
  system missing from the list, open an issue.
- **`platform.runs_on`**: `["switch"]`, `["switch2"]` or both. Omitted means `["switch"]`. PortZone shows the others
  but won't install them.

### Installing

- **`install.steps`**: what to do with your release files, in order. Each step takes one file and either:
  - `"unzip": "<folder>"`: extracts the zip there, keeping its folders. A zip that holds `switch/<folder>/...`
    unzips to `"sdmc:/"`. Add `"from": "bundle/"` to take only that folder of the zip. A `from` that starts with
    `*/` means the zip's one top folder, whatever its name, for zips whose top folder carries the version
    (`"*/"`, `"*/switch/"`). Into `"sdmc:/"`, loose files at the zip's top (a README, a licence, an `.nsp`) are left
    out, and backslashes in a zip's paths count as folders.
  - `"copy": "<folder>"`: puts the file there as it is. Add `"name"` to rename it.

  `asset` matches the **end** of a file name, ignoring case; make it specific enough to skip debug builds
  (`halo-switch-release.zip`, not `.zip`). PortZone uses the newest stable release that has a file for every step. A
  later step overwrites what an earlier one wrote, so "unzip the data, then copy the newer `.nro` over it" works, but
  an existing file inside a `save`, `saves` or `savedata` folder is never replaced, and reinstalling or removing the
  port never deletes one: a release that ships empty saves can't wipe the player's. Omit `steps` when a PC tool makes
  everything.
- **`install.binary`**: where the `.nro` ends up. Its presence is how PortZone and Sphaira know the port is installed.
- **`release.prerelease`**: `true` when your releases are all prereleases. Otherwise players can turn on **Test
  builds** per game themselves.
- **`launch.full_memory`** (default `true`): the port needs title takeover or a forwarder, not the Album applet.
  **`launch.notes`**: what breaks if done wrong (forwarder settings), in-game menus worth knowing.

### What the player brings

- **`game_data.dir`**: the game folder. Every path below is relative to it and case-insensitive. When the player's
  files go in several top-level folders (a PC build that writes `switch/Terraria.nro` and `mono/`), use `"sdmc:/"`,
  the card's root, and give paths from there (`switch/Terraria.nro`, `mono/`). Players then drop the build's folder,
  or its `switch` and `mono` folders together, and each part goes where it belongs.
- **Without `game_data`**, PortZone installs the release and shows the port's README on its page for where the
  player's files go, as it does for a manual install. Most of the store's install files start that way.
- **Inputs and options**: an input is something the player brings; it is met when **every** file of **any one** of its
  options is present. Use options for alternatives (`.iso` or `.xiso`; a dump or its extracted files), and
  `"required": false` for extras such as an expansion. An option's `url` is only for files their owner gives away
  (shareware, a mod page).
- **Files**: `*` and `?` work in the last part (`*.3ds`). A trailing `/` is a folder:
  - `"match": "*.map"`: the folder must hold files of that kind; only those are sent or moved into it.
  - `"markers": ["liblist.gam", "halflife.wad"]`: for whole game folders (a PC game's data, a mod pack). 2 to 5 files
    inside it that prove it's the right one, usually what your port checks or loads first. Never list every file.
    The folder holding every marker is the one copied, with everything in it, whatever the player named it. Pick
    markers only that game has: a `config.cfg` proves nothing.
  - `size` and `sha256`: only when exactly one version works and you know the values. Hashes are checked for files up
    to 64 MiB on the SD card, and for any size as files are uploaded.
- How PortZone finds the files the player offers: a file by its name (and `size`), with missing leading folders allowed
  (`import/code.bin` is found as `dump/code.bin` when the option's other files are beside it); a folder by its
  `markers`, else its name and `match`. When two ports want the same file, or two files fit one input, the player
  chooses.

### Conversions and what the port makes

- **`prepare.where: "switch"`**: your port converts the player's files on first start. List what it leaves in `done`,
  so a player who deleted their disc image after converting still shows as ready.
- **`prepare.where: "pc"`**: the player runs a tool on a computer first; `inputs` are the files that tool makes. The
  store lists the port under Build on PC. **`prepare.tool`** (`name`, `url`) links to your web installer, your tool's
  download page, or a guide when there is no tool; PortZone's upload page shows it as step 1.
- **`generated`**: settings, saves, logs and caches your port creates, so players know they aren't missing.

### Steps

One action per step, in order, starting with a verb ("Copy", "Extract", "Start"). Exact paths without `sdmc:/`
(`switch/oot3dre/`). Say which versions or regions work and which don't.

### Achievements

Nothing to add to the install file. A rexglue port's page lists the achievements it saved: PortZone looks for an
`achievements` folder in the port's folder (where `install.binary` is, `game_data.dir`) or one folder below it
(`User/`, or the runtime's default `<app name>/`). It reads the runtime's `<TitleID>.toml` for what was unlocked and
when. For names, write `names.toml` beside it at each start, as fnxf_xiii does from `default.xex`'s XDBF: a `title_id`
(eight hex digits) and an `[[achievements]]` table each with `id`, `gamerscore`, and `label_<language>`,
`description_<language>` and `locked_<language>` for the game's languages (`english`, `german`, `french`, `spanish`,
`italian`). Without it, PortZone shows only how many were unlocked and when.

## Checking your file

```sh
pip install jsonschema
python3 store/scripts/build_store.py --check
```

run from a clone of this repository (or your fork) with your change in `store/ports/<id>.json`, checks every install
file against the schema before you open the pull request; pull requests run it too. To see a file in PortZone on a
PC before it is merged, put it in a folder as `<id>.json` and start the app with `--drafts <that folder>`; see
[development.md](development.md).

## Rules

- **No game data.** Never link to ROMs, disc images, keys, firmware or extracted game files.
- **No ways around copy protection.** Say which file the player needs ("your own cartridge dump, .3ds"), not how to
  get it past protection: no decryption tools or key and firmware dumping guides, and no links to them.
- **Facts from the port's docs.** Every file name, folder and version must match what its README and releases say.
