# Adding a port

**To get a port into PortZone, [open an issue](https://github.com/JohnUzoka/portzone-nx/issues/new?template=add-port.yml)**
with the form "Add a port": its repository, the game, and what a player needs. The store adds the port to its list
and, when it can, writes its install file; you don't need to edit anything here. Porters adding their own port can
do the same. Nothing goes in the port's own repository.

The rest of this page is the format reference, for the maintainers (and coding agents) who add ports from those
issues, and for anyone fixing a port by pull request. It is exact: the store's check enforces it.

A port gets into PortZone in up to two parts, both in this repository:

| Part | Where | Required | What players get |
|---|---|---|---|
| An entry in `ports.json` | [`store/ports.json`](store/ports.json) | Yes | The port is listed. Without an install file, the app shows its README and release files, and the player picks where things go. |
| The install file | `store/ports/<id>.json` | No | One-button install, a checklist of the player's files, automatic file placement. See [docs/portzone-json.md](docs/portzone-json.md). |

Anyone can change either by pull request (without write access, fork; GitHub's edit button on a file does that for
you) or by a reply on the port's issue. A `portzone.json` in the port's own repository is ignored.

## The `ports.json` entry

Add one object to `ports` in [`store/ports.json`](store/ports.json), keeping the list sorted by `id`:

```json
{
  "id": "<lowercase id: a-z 0-9 . _ ->",
  "url": "https://github.com/<owner>/<repo>",
  "title": "<the game's name, as players know it>",
  "author": "<who made the Switch port>",
  "description": "<see below>",
  "platform": { "original": "<the system the game was made for, like Xbox 360>" }
}
```

- `id`: short and stable; Sphaira's package name and the name of the port's install file (`store/ports/<id>.json`).
  Use the folder the port already uses if it has one (`sa2-nx`, `oot3dre`). A port without an install file installs
  to `switch/<repository name>` by default.
- `url`: the repository whose **releases** hold the Switch build. Exactly `https://github.com/<owner>/<repo>`: no
  `/releases`, no trailing slash, no `.git`. A repository that makes several games (one builder for Terraria and
  tModLoader) has one entry, with its own `id` and install file, per game.
- `icon`, `banner` (optional): HTTPS PNG or JPEG, for ports whose install file has none (sizes in the guide).
- `platform` (optional): as in an install file, for ports without one. The systems are listed in the schema.
- `description`: one or two sentences, at most 511 characters: `<what it is: the game, and how it was made
  (decompilation, recompilation, source port)>. Needs your own <exactly what the player must own>.` Plain and factual,
  no "amazing", emoji or version numbers; name the format the player must own ("your own Xbox disc image").

## Where the facts come from

In this order: the port's README, its install docs, its latest release notes, its issues. **Never guess a file name,
folder or version.** If something is not written down anywhere, leave it out and say so in the issue.

## Rules

- **No game data.** Never link to ROMs, disc images, keys, firmware or extracted game files.
- **No ways around copy protection.** Say which file the player needs, not how to get it past protection: no
  decryption tools or key and firmware dumping guides, and no links to them.
- **Images are linked, never copied.** `icon` and `banner` (in `ports.json` or in an install file) point at images
  that already exist: in the port's own repository, or on SteamGridDB for the store's fallback icons. A game's own
  logo, box art or key art is fine when the port's repository already publishes it; the store keeps no copy of it
  (PortZone's SD card caches what a player's console downloaded). The one exception is [`store/icons/`](store/icons/),
  for an icon the port's repository has no image file for: its README lists each file's source and licence. An image
  must not suggest that a company endorses the port, and the owner of an image can ask for it to be dropped, in an
  issue.
- **Fallback icons.** For a port with no icon of its own, the store may show an icon from
  [SteamGridDB](https://www.steamgriddb.com) (community-uploaded, credited in PortZone's About). The store's daily
  build picks it; [`store/art.json`](store/art.json) records which SteamGridDB game each port was matched to, and
  matches it is unsure of wait in the "Store icons to review" issue. To correct one, set its entry's `game` to the
  right SteamGridDB game id (the number in `https://www.steamgriddb.com/game/<id>`), `status` to `reviewed` and
  `icon` to `null`; to remove one, set `status` to `none`. Either in an issue or by pull request. An install file's
  `icon` always replaces the fallback.
- **Projects only.** List open repositories whose releases hold the port. No repackaged copies of someone else's
  build, and nothing that bundles a game's own files.
- Don't copy descriptions from other stores word for word (HB App Store metadata is CC-BY-SA).
- One port per issue.

## Checking your work

```sh
pip install jsonschema
python3 store/scripts/build_store.py --check
```

It checks `ports.json` and every install file in `store/ports/`. `store/manifests.json` and `store/sphaira.json` are
generated: don't edit them; the store's workflow rebuilds them once a change reaches `main`.

Every day the workflow also checks each install file against its port's newest release and lists the ones that no
longer match (a renamed release file, say) in one open issue, "Store installs to fix" (label
`store-installs`), beside "Store icons to review". Fix them by pull request to `store/ports/<id>.json`; the issue
closes when none are left.

## Adding a port from an issue

- [ ] `ports.json` entry added, list still sorted by `id`.
- [ ] `store/ports/<id>.json` written when the port's docs say enough for one.
- [ ] `python3 store/scripts/build_store.py --check` passes.
- [ ] Every file name, folder and version comes from the port's own docs (link them in the issue).
- [ ] The description follows the shape above.
- [ ] No links to game data.
- [ ] The issue is closed with a link to the change.
