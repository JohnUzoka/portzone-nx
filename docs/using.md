# Using PortZone

## Browse, Installed, Game files

**Browse** lists every port, as cards or a grid of icons. **Search** (or **−**) finds games by name, author or
system. **Filter and view** (or **X**) chooses the kind of port, the system the game came from (PC, 3DS, Xbox 360,
source code...), the console its release runs on (Switch or Switch 2), the order (name A-Z or Z-A, or by system) and
cards or grid. **Installed** has the same search and choices. A game without an icon of its own shows one from
SteamGridDB when the store found a match. After an update, PortZone shows what's new once. The kinds:

- **Easy Setup**: the store has an install file for the port. One-button install, a checklist of your files, the
  folder layout.
- **Prepare on PC**: PortZone installs the game; a tool on a PC makes its files from your copy. PortZone links the
  tool, shows the steps, checks the result.
- **Build on PC**: a tool on a PC makes everything, the game included. Nothing to download in PortZone: it links the
  tool, takes what the tool made (upload page or SD card) and checks it.
- **Manual**: the store has no install file for it. Its README and Switch release files; you pick where a file goes.

**Installed** lists ports for the configured console whose NRO or installation record is on the SD card. A shared
NRO path does not make a Switch 2-only port appear installed on Switch 1, or vice versa. **Game files** gets your
files into place. **About** has the theme, console, language, updates and sources. **Y** reloads the port list.

**Achievements**: a game's page lists the achievements its port saved on the SD card. Xbox 360 ports built with
rexglue keep them in an `achievements` folder inside their own (`User/achievements/` and the like). With the names
the port writes there (`names.toml`), every achievement shows, in your language when the game has it, with its
gamerscore and the day you unlocked it; without them, only how many you unlocked and when.

**Console** (About): Switch or Switch 2. PortZone can't tell them apart, so set it once: games with a separate Switch
2 build install that build on a Switch 2, and games made for the other console are listed but not installed.

**Language**: PortZone follows the console's language (English, Spanish, French, German, Italian, Portuguese (Brazil),
Japanese, Simplified Chinese; any other shows English). **Language** in About overrides it from the next start. Game
titles and descriptions stay as their porters wrote them. The upload page follows the browser's language.

## Launching and HOME-menu shortcuts

**Launch** on an installed game's page immediately uses a valid PortZone-owned shortcut or a verified existing
shortcut, with no launch prompt. An owned shortcut takes priority; when several external shortcuts target the
game's NROs, choose one. PortZone closes completely and starts the registered title with its address-space and
CPU-core settings. An interrupted owned shortcut must be recovered before launching. A failed title request is
shown as an error, not silently replaced with an NRO launch under different settings.

Without a matching shortcut, Launch hands the NRO to the existing homebrew loader. If the package has
several NROs (MW3's campaign and multiplayer, for example), choose one; it launches immediately after selection.
The NRO inherits PortZone's memory and address space; games needing full memory cannot take this path from Album mode. Reopen
PortZone through a title override or use a dedicated forwarder. Desktop builds do not launch Switch NROs.

**Existing shortcut detected** means PortZone verified the installed shortcut's explicit NRO target, not its
display name. Select it for a brief explanation: back up saves, remove the software from the HOME menu,
then install a PortZone shortcut to manage it here. PortZone never removes these external shortcuts.

**Install shortcut** opens optional HOME-menu shortcut setup on Switch 1. It needs full-memory mode,
Atmosphere-compatible CFW, and access to the console's content/application-manager services. It takes the icon
from the installed NRO; there is no PC tool, key-file download, or `prod.keys` requirement.

- The default is 36-bit address space and three CPU cores; no technical choice is required. If the package has
  several NROs, choose which one the shortcut starts. **About → Advanced shortcut settings** has the 32-/39-bit
  and four-core options. Changes apply only to new shortcuts; existing shortcuts keep their settings.
  Four-core mode has its own warning about shared system services.
- **Install shortcut** shows a ban-risk warning before registering a HOME-menu title: installing unofficial
  shortcuts can get the console banned from Nintendo's online services. Cancel leaves it unchanged. Keep PortZone
  open until installation finishes. This writes registered content to the SD card, not just a file into `switch/`.
- The game-page action changes to **Remove shortcut** when PortZone has an owned shortcut. It opens the removal
  confirmation directly and changes back to **Install shortcut** afterward. Removal leaves the game's NRO, files
  and saves untouched; shortcuts made by Sphaira or another installer are never removed. Remove first to change settings.
- An interrupted installation retains a recovery record and offers removal before another creation attempt.
  A title-ID collision is an error, not permission to overwrite another application.
- Switch 2 and desktop builds explain that shortcut installation is unsupported; they do not create fake records.

## Getting your files onto the SD card

PortZone matches what you offer against what each port needs and puts every file where its port wants it; you never
sort files yourself. From the Game files tab, or from a game's page for just that game:

- **Send from phone or PC**: while that screen is open, the Switch serves a page on your network
  (`http://<switch address>:8080/?k=<key>`). Phone or PC and Switch must be on the same network; no internet needed.
  Drop files or whole folders, several at once, even a folder of many games: the browser sends only names and sizes,
  PortZone answers with what it found and where it goes, and only those files are uploaded. A PC build's output (an
  `sdcard` folder, or its `switch` and `mono` folders together) goes to the card's root, each part where it belongs.
  Each is checked (size, and SHA-256 when the
  port lists one) before it's put in place. For a Build on PC game the page starts with the tool's link. The page's
  list of games can be searched and sorted too.
- **Find on SD card**: copied files somewhere on the card yourself (with a card reader, FTP, MTP)? PortZone searches
  the card (not the system's or CFW's folders, its own data, or the ports' folders) and moves what you pick into
  place. A folder that came over whole is removed once empty; the folder a single file came from stays.
- **Placing files yourself**: on the upload page every game has **Choose where files go myself**, a file browser that
  opens at the game's folder (or `switch/<repository name>`). Make folders and upload files or whole folders where
  you want. The system's and CFW's folders and PortZone's own data are off limits.

When two ports want the same file, or two files fit one game (two `.3ds` dumps), PortZone asks you. A single file over
4 GB needs an exFAT SD card.

## Updates

- **PortZone itself**: at start (unless turned off in About) it checks for a new version; Browse shows a banner, and
  **See update** downloads it, checks it and offers to restart.
- **Your games**: the same check looks at every game PortZone installed, and at games installed some other way whose
  `.nro` is a release file as published (its SHA-256 matches one GitHub lists, which tells its version). One with a
  new release shows **Update: <tag>** on its card, the sidebar reads **Installed (N)**, and the game's page has
  **Update to**. If GitHub didn't answer for some games (no internet yet, or its limit of 60 requests an hour), coming
  back from a game's page tries again, at most every two minutes; a game's page that finds an update also marks it.
- **Test builds**: a game whose repository has prereleases gets a **Test builds** switch on its page. On, Install,
  Update and the check use the newest release, prereleases included.
- **Favorites, seen and sorting**: a game's page has a **Favorite** switch. Favorites show a **Favorite** tag on their
  card (an accent-coloured title on a grid tile), and the Filter and view menu's **Favorites** switch lists only them.
  A game whose page you have opened shows a muted **Seen** tag (a muted title on a grid tile). **Sort** also offers
  **Recently updated** (the date of a port's newest release) and **Recently added** (when the store listed it); ports
  with no date come last.
- **Filters are kept**: kind, system, console and Favorites stay as you left them, separately for Browse and Installed
  (the search is not kept). **Reset**, beside Search while anything is filtered, clears them and the search.
  Favorites, seen games, filters and the sort are kept in `config/portzone/settings.json`.
- **The console's date**: downloads need it right. A date in the past (a reboot can reset it to January when the
  console can't reach Nintendo's time servers) makes every website's certificate look not yet valid, so the store,
  icons and updates fail. Browse and Installed then show a red banner with the console's date: set today's date in
  System Settings > System > Date and Time.

## What PortZone does and doesn't touch

PortZone never downloads game data. Release downloads are checked against GitHub's SHA-256. Removing a port deletes
only the files PortZone installed (recorded in `sdmc:/config/portzone/installed/`); your game files and saves stay.
HOME-menu shortcuts are separate: remove them on the game's shortcut page. Their ownership/recovery records are
in `sdmc:/config/portzone/forwarders/`; do not delete those records before removing the shortcuts.
