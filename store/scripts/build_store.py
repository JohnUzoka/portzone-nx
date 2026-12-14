#!/usr/bin/env python3
"""Check the store and build its generated files.

The store keeps every port's install file itself: ports/<id>.json (a portzone.json; see
docs/portzone-json.md), beside its ports.json entry. Ports without one are manual installs.

  manifests.json  every port's install file, so PortZone reads one file at start
                  instead of one per port; "art": fallback icons from SteamGridDB for
                  ports with no icon of their own; "dates": when each port was added to
                  the store and when its newest release came out (Unix time, for sorting)
  sphaira.json    Sphaira's store format: the ports whose install Sphaira can do
  art.json        which SteamGridDB game each port is (reviewable; see CONTRIBUTING.md)

  build_store.py                     check, then write all three
  build_store.py --check             check only (pull requests); no SteamGridDB or GitHub lookups
  build_store.py --review-out MD     also write the ports whose game is unsure to MD
                                     (empty when there are none; not written without the key)
  build_store.py --installs-out MD   also read every port's releases: check each install against its port's
                                     newest release and write the ones that no longer match to MD (empty when
                                     none), and refresh "dates" (without it they are kept as they were)

Icons are looked up with the SteamGridDB API key in SGDB_API_KEY; without it the lookups are
skipped and art.json is used as it is. Releases are read with the GitHub API, with GITHUB_TOKEN
when it is set (60 requests an hour without it).
"""

import argparse
import json
import os
import re
import sys
import time
import unicodedata
import urllib.error
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
from difflib import SequenceMatcher
from pathlib import Path

import jsonschema
from referencing import Registry, Resource

ROOT = Path(__file__).resolve().parent.parent
PORTS = ROOT / "ports.json"
SPHAIRA = ROOT / "sphaira.json"
MANIFESTS = ROOT / "manifests.json"
INSTALLS = ROOT / "ports"
ART = ROOT / "art.json"
STORE_REPO = "https://github.com/JohnUzoka/portzone-nx"
PORTS_SCHEMA = ROOT / "schema" / "ports.schema.json"
PORTZONE_SCHEMA = ROOT / "schema" / "portzone.schema.json"


def schema_errors(schema_path, document, where):
    # Both schemas by their $id, so ports.schema.json can use portzone.schema.json's definitions.
    registry = Registry().with_resources(
        (s["$id"], Resource.from_contents(s))
        for s in (json.loads(p.read_text()) for p in (PORTS_SCHEMA, PORTZONE_SCHEMA)))
    validator = jsonschema.Draft202012Validator(json.loads(schema_path.read_text()), registry=registry)
    return [f"{where}: {'/'.join(map(str, e.absolute_path)) or '(top)'}: {e.message}"
            for e in validator.iter_errors(document)]


def load_install(port):
    """(the port's install file or None, its path): ports/<id>.json."""
    path = INSTALLS / f"{port['id']}.json"
    if not path.exists():
        return None, path
    try:
        return json.loads(path.read_text()), path
    except json.JSONDecodeError as e:
        return e, path


def github_releases(repo, token):
    """The repository's 20 newest releases (no drafts), newest first; or what went wrong, as text. When GitHub's list
    comes back empty although the repository has a release (it happens), its latest release alone."""
    headers = {"User-Agent": "portzone", "Accept": "application/vnd.github+json"}
    if token:
        headers["Authorization"] = f"Bearer {token}"

    def get(path):
        for attempt in range(3):  # GitHub answers 502 now and then
            request = urllib.request.Request(f"https://api.github.com/repos/{repo}/{path}", headers=headers)
            try:
                with urllib.request.urlopen(request, timeout=30) as response:
                    return json.load(response)
            except urllib.error.HTTPError as e:
                if e.code < 500 or attempt == 2:
                    raise
                time.sleep(2 ** attempt)

    try:
        releases = [r for r in get("releases?per_page=20") if not r.get("draft")]
        if not releases:
            try:
                releases = [get("releases/latest")]
            except urllib.error.HTTPError as e:
                if e.code != 404:
                    raise
        return releases
    except urllib.error.HTTPError as e:
        return f"GitHub answered {e.code}"
    except (OSError, json.JSONDecodeError) as e:
        return str(e)


def repo_of(port):
    """The port's GitHub repository, owner/name."""
    return port["url"].removeprefix("https://github.com/")


def release_time(releases):
    """Unix time the newest stable release came out (the newest of all when none is stable); None when `releases` is
    what github_releases returns for a failure, or empty."""
    if not isinstance(releases, list) or not releases:
        return None
    newest = next((r for r in releases if not r.get("prerelease")), releases[0])
    published = newest.get("published_at")
    return int(datetime.fromisoformat(published.replace("Z", "+00:00")).timestamp()) if published else None


def port_dates(ports, previous, releases_by_repo, now):
    """manifests.json's "dates": port id -> {"added", "updated"}, Unix time. "added" is when a build first saw the port,
    kept from `previous` (the dates in the manifests.json being replaced); "updated" is its newest release's, or the
    previous one when the releases were not read."""
    dates = {}
    for port in ports:
        before = previous.get(port["id"], {})
        entry = {"added": before.get("added", now)}
        updated = release_time(releases_by_repo.get(repo_of(port))) or before.get("updated")
        if updated:
            entry["updated"] = updated
        dates[port["id"]] = entry
    return dict(sorted(dates.items()))


# A release file built for the Switch, by its name: "-Switch.zip", "foo_nx.nro", "bar-nx2.zip".
SWITCH_FILE = re.compile(r"switch|(^|[^a-z])nx([^a-z]|$)|\.nro$", re.IGNORECASE)


def install_problem(store, releases):
    """What to fix in the install file, or None. The app takes the newest release that has a file ending in every
    step's `asset`. A newest release without one is only a problem when it has Switch files of another name (they were
    renamed: players get an older release), or when no release has them; one with no Switch build at all just isn't
    for the Switch, and PortZone already installs the newest that is."""
    steps = store.get("install", {}).get("steps", [])
    if not steps:
        return None  # made on a PC: nothing PortZone downloads
    if isinstance(releases, str):
        return f"releases could not be read: {releases}"
    eligible = [r for r in releases if store.get("release", {}).get("prerelease", False) or not r.get("prerelease")]
    if not eligible:
        return "no release to install"
    newest = eligible[0]
    names = [a["name"] for a in newest.get("assets", [])]
    missing = [s["asset"] for s in steps if not any(n.lower().endswith(s["asset"].lower()) for n in names)]
    if not missing:
        return None
    installable = next((r["tag_name"] for r in eligible
                        if all(any(a["name"].lower().endswith(s["asset"].lower()) for a in r.get("assets", []))
                               for s in steps)), None)
    switch_files = [n for n in names if SWITCH_FILE.search(n)]
    if installable and not switch_files:
        return None
    wanted = ", ".join(f"`{m}`" for m in missing)
    found = f"PortZone installs {installable} instead" if installable else "PortZone can't install any release"
    if switch_files:
        return (f"the newest release, {newest['tag_name']}, has {', '.join(f'`{n}`' for n in switch_files)} but no "
                f"file ending in {wanted}: {found}")
    return f"the newest release, {newest['tag_name']}, has no file ending in {wanted}: {found}"


def installs_markdown(problems, ports):
    """The installs that no longer match their port's releases, for the "Store installs to fix" issue; empty when
    there are none."""
    if not problems:
        return ""
    lines = [
        f"The store's daily build found {len(problems)} ports whose install file no longer matches their releases "
        "(Switch files renamed in the newest release, or no release PortZone can install). Fix each in "
        "`store/ports/<id>.json` by pull request: usually `install.steps[].asset`, a suffix of the release file's "
        "name, or `from`, the zip's folder. A newest release with no Switch build at all isn't listed: PortZone "
        "installs the newest one that has it.",
        "",
    ]
    for port_id, problem in sorted(problems.items(), key=lambda p: ports[p[0]]["title"].lower()):
        port = ports[port_id]
        lines.append(f"- **{port['title']}** ([`{port_id}.json`]({STORE_REPO}/blob/main/store/ports/{port_id}.json), "
                     f"[releases]({port['url']}/releases)): {problem}")
    return "\n".join(lines) + "\n"


def sd_relative(path):
    return path.removeprefix("sdmc:/")


def file_text(file):
    text = file["path"] + (file["match"] if "match" in file else "")
    return f"{text} ({file['note']})" if "note" in file else text


def render_details(port, store):
    """Plain text for Sphaira's details pane."""
    description = store.get("description", port["description"])
    lines = [description, "", "Install"]
    lines += [f"{n}. {step}" for n, step in enumerate(store["steps"], 1)]

    data = store.get("game_data")
    if data:
        folder = sd_relative(data["dir"])
        lines += ["", f"Your files, in {folder}/" if folder else "Your files, on the SD card"]
        for item in data["inputs"]:
            kind = "required" if item.get("required", True) else "optional"
            options = item["options"]
            if len(options) == 1:
                lines.append(f"- {item['label']} ({kind}): {', '.join(map(file_text, options[0]['files']))}")
                continue
            lines.append(f"- {item['label']} ({kind}), one of:")
            for option in options:
                lines.append(f"  - {option['label']}: {', '.join(map(file_text, option['files']))}")
        prepare = data.get("prepare")
        if prepare:
            where = "On the Switch" if prepare["where"] == "switch" else "On a PC"
            tool = f", with {prepare['tool']['name']} ({prepare['tool']['url']})" if "tool" in prepare else ""
            lines += ["", f"{where}{tool}: {prepare['summary']}"]

    launch = store.get("launch", {})
    notes = []
    if launch.get("full_memory", True):
        notes.append("Start it with full memory: hold R while starting a game, or use a forwarder. Not from the Album.")
    notes += launch.get("notes", [])
    if notes:
        lines += ["", "Launch"] + [f"- {note}" for note in notes]
    return "\n".join(lines)


def images(port, store):
    """Icon and banner URLs, in the app's order: portzone.json, then ports.json, then the owner's avatar."""
    repo = port["url"].removeprefix("https://github.com/")
    raw = f"https://raw.githubusercontent.com/{repo}/HEAD/"
    icon = raw + store["icon"] if "icon" in store else port.get("icon", f"https://github.com/{repo.split('/')[0]}.png?size=256")
    banner = raw + store["banner"] if "banner" in store else port.get("banner")
    return icon, banner


def sphaira_install(store):
    """Sphaira's asset/target/stripPrefix for the port, or None when Sphaira cannot do what the steps say."""
    steps = store["install"].get("steps", [])
    if len(steps) != 1:
        return None
    step = steps[0]
    if "unzip" in step:
        fields = {"asset": step["asset"], "target": step["unzip"]}
        if "from" in step:
            fields["stripPrefix"] = step["from"]
        return fields
    if step["asset"].lower().endswith(".nro") and "name" not in step:
        return {"asset": step["asset"], "target": step["copy"]}
    return None  # Sphaira copies only .nro files, under their own name


def sphaira_entry(port, store, install):
    icon, banner = images(port, store)
    entry = {
        "name": port["id"],
        "title": port["title"],
        "author": port["author"],
        "description": store.get("description", port["description"]),
        "details": render_details(port, store),
        "url": port["url"],
        "release": "latest",
        **install,
        "marker": store["install"]["binary"],
        "icon": icon,
    }
    if banner:
        entry["banner_url"] = banner
    return entry


def write_if_changed(path, document):
    text = json.dumps(document, indent=2, ensure_ascii=False) + "\n"
    if not path.exists() or path.read_text() != text:
        path.write_text(text)
        return True
    return False


# SteamGridDB fallback icons ----------------------------------------------------------------------------------------
# art.json says which SteamGridDB game each port is; manifests.json's "art" holds the icon of every confident or
# reviewed match, for ports with no icon of their own. The app always prefers a port's own icon.

SGDB_API = "https://www.steamgriddb.com/api/v2"
SGDB_AGENT = "PortZone store"
SGDB_GAME_PAGE = "https://www.steamgriddb.com/game/"
ART_STATUSES = ("auto", "reviewed", "review", "none")
ART_USED = ("auto", "reviewed")
ART_FIELDS = ("status", "game", "name", "icon", "candidates")
ICON_MAX_BYTES = 1 << 20
ICON_MIMES = ("image/png", "image/jpeg")
CANDIDATES = 5
REVIEW_MAX_CHARS = 60000  # GitHub issue bodies hold 65536


class SteamGridDB:
    """The store's few SteamGridDB calls. The key goes only into the Authorization header of API requests: never
    into URLs, messages or files, and never to the image CDN."""

    def __init__(self, key):
        self._key = key

    @staticmethod
    def _fetch(url, method="GET", headers=None):
        """(body, response headers), retrying with backoff on 429, 5xx and network errors."""
        request = urllib.request.Request(url, method=method, headers={"User-Agent": SGDB_AGENT, **(headers or {})})
        for attempt in range(6):
            try:
                with urllib.request.urlopen(request, timeout=30) as response:
                    return response.read(), response.headers
            except urllib.error.HTTPError as e:
                if (e.code != 429 and e.code < 500) or attempt == 5:
                    raise
                retry_after = e.headers.get("Retry-After", "")
                delay = int(retry_after) if retry_after.isdigit() else 2 ** attempt
            except OSError:
                if attempt == 5:
                    raise
                delay = 2 ** attempt
            time.sleep(min(delay, 60))

    def _api(self, path):
        """The response's data, or None when SteamGridDB has nothing there (404)."""
        try:
            body, _ = self._fetch(SGDB_API + path, headers={"Authorization": f"Bearer {self._key}"})
        except urllib.error.HTTPError as e:
            if e.code == 404:
                return None
            raise
        return json.loads(body)["data"]

    def search(self, term):
        return self._api("/search/autocomplete/" + urllib.parse.quote(term.replace("/", " "), safe="")) or []

    def game_name(self, game):
        data = self._api(f"/games/id/{game}")
        return data["name"] if data else None

    def icons(self, game, mime):
        """The game's static icons; the API filters PNG itself but has no JPEG filter, so JPEG means all of them."""
        query = {"types": "static", "nsfw": "false", "humor": "false", "epilepsy": "false"}
        if mime == "image/png":
            query["mimes"] = mime
        return self._api(f"/icons/game/{game}?{urllib.parse.urlencode(query)}") or []

    def square_grids(self, game):
        """The game's static square covers (512x512, 1024x1024), PNG or JPEG: for games with no icon."""
        query = {"dimensions": "512x512,1024x1024", "mimes": ",".join(ICON_MIMES), "types": "static",
                 "nsfw": "false", "humor": "false", "epilepsy": "false"}
        return self._api(f"/grids/game/{game}?{urllib.parse.urlencode(query)}") or []

    def size(self, url):
        """Content-Length of an image, or None when the CDN doesn't say or doesn't have it."""
        try:
            _, headers = self._fetch(url, method="HEAD")
        except urllib.error.HTTPError:
            return None
        length = headers.get("Content-Length", "")
        return int(length) if length.isdigit() else None


NUMBER_WORDS = {"one": "1", "two": "2", "three": "3", "four": "4", "five": "5", "six": "6", "seven": "7",
                "eight": "8", "nine": "9", "ten": "10"}


def normalize_title(name):
    """Lowercase; & as "and", + as "plus"; no diacritics, punctuation or leading "the"; letters and digits apart
    ("TD5" as "td 5"); number words as digits, and "Episode I" (or Part, Chapter...) as "episode 1"; single spaces."""
    text = "".join(c for c in unicodedata.normalize("NFKD", name) if not unicodedata.combining(c))
    text = text.lower().replace("&", " and ").replace("+", " plus ")
    text = re.sub(r"['’]", "", text)
    text = re.sub(r"[^\w\s]|_", " ", text)
    text = re.sub(r"(?<=[a-z])(?=\d)|(?<=\d)(?=[a-z])", " ", text)
    text = re.sub(r"\b(episode|part|chapter|volume|vol|book) i\b", r"\1 1", text)
    words = [NUMBER_WORDS.get(word, word) for word in text.split()]
    return " ".join(words).removeprefix("the ")


# Words that name an edition of a game rather than the game: "Asphalt 5 HD" is SteamGridDB's "Asphalt 5", and
# "Zuma" its "Zuma Deluxe".
EDITION_WORDS = re.compile(r"\b(hd|classic|deluxe|plus|mobile|for mobile|to go|"
                           r"(definitive|enhanced|special|complete) edition)\b")


def core_title(name):
    """normalize_title without a trailing parenthetical ("Dead Space (Mobile)") or edition words."""
    bare = re.sub(r"\s*\([^()]*\)\s*$", "", name) or name
    return " ".join(EDITION_WORDS.sub(" ", normalize_title(bare)).split())


ROMAN = {"ii": "2", "iii": "3", "iv": "4", "vi": "6", "vii": "7", "viii": "8", "ix": "9"}


def sequel_numbers(normalized):
    """The numbers in a normalized title, Roman numerals as digits: "Red Alert 2" and "Red Alert 3" are not close."""
    return sorted(ROMAN.get(word, word) for word in normalized.split() if word.isdigit() or word in ROMAN)


def ranked(term, results):
    """[(similarity, result)], most similar first."""
    wanted = normalize_title(term)
    scored = [(SequenceMatcher(None, wanted, normalize_title(r["name"])).ratio(), r) for r in results]
    return sorted(scored, key=lambda s: -s[0])


# The years each original platform's games came out in, to tell apart SteamGridDB games with the same name: the
# Arcade "Killer Instinct" is the 1994 one, the Mobile "NBA Jam" not the 2003 one.
PLATFORM_YEARS = {
    "Mobile": (2008, 9999), "Arcade": (1970, 2012), "PC Engine": (1987, 1999), "Genesis": (1988, 1998),
    "Game Boy": (1989, 2003), "SNES": (1990, 2000), "PlayStation": (1994, 2006), "N64": (1996, 2002),
    "Game Boy Color": (1998, 2003), "Dreamcast": (1998, 2003), "PlayStation 2": (2000, 2013),
    "Game Boy Advance": (2001, 2009), "Xbox": (2001, 2009), "GameCube": (2001, 2008), "DS": (2004, 2015),
    "PSP": (2004, 2015), "Xbox 360": (2005, 2017), "Wii": (2006, 2014), "3DS": (2011, 2020),
    "PS Vita": (2011, 2020), "Wii U": (2012, 2018), "PlayStation 4": (2013, 2025),
}


def release_year(result):
    released = result.get("release_date")
    return time.gmtime(released).tm_year if isinstance(released, int) else None


def pick_among(sgdb, port, results):
    """The one of several equally named results that is the port's game, else None: the year in the title's
    parentheses ("Sonic the Hedgehog (2006)"), else releases from the port's platform's years; then the one with the
    most icons, when it has more than the others."""
    if len(results) == 1:
        return results[0]
    year = re.search(r"\((\d{4})\)\s*$", port["title"])
    if year:
        same_year = [r for r in results if release_year(r) == int(year[1])]
        if len(same_year) == 1:
            return same_year[0]
    platform = (port.get("platform") or {}).get("original")
    if platform in PLATFORM_YEARS:
        first, last = PLATFORM_YEARS[platform]
        in_years = [r for r in results if release_year(r) and first <= release_year(r) <= last]
        if len(in_years) == 1:
            return in_years[0]
        results = in_years or results
    counted = sorted(((len(sgdb.icons(r["id"], "image/jpeg")), r) for r in results), key=lambda c: -c[0])
    if counted[0][0] > counted[1][0]:
        return counted[0][1]
    return None


# A maker's name in front of a game's: "Tom Clancy's", "Disney's", "Sid Meier's".
OWNER_PREFIX = re.compile(r"^[A-Z][\w.]*(?: [A-Z][\w.]*)?['’]s ")


def fuzzy_match(term, results):
    """The results named like the one result at least 0.93 similar to the term, 0.08 ahead of the next other name,
    and with the same numbers; else []."""
    best_by_name = {}
    for score, result in ranked(term, results):
        best_by_name.setdefault(normalize_title(result["name"]), score)
    scored = sorted(best_by_name.items(), key=lambda s: -s[1])
    if not scored:
        return []
    (name, best), runner_up = scored[0], scored[1][1] if len(scored) > 1 else 0.0
    if best >= 0.93 and best - runner_up >= 0.08 and sequel_numbers(name) == sequel_numbers(normalize_title(term)):
        return [r for r in results if normalize_title(r["name"]) == name]
    return []


def confident_match(sgdb, port, searches):
    """The result that is clearly the game of the searched terms ([(term, results)], best term first), else None.
    Each rule is tried on every term before the next: the same normalized name; the term without edition words
    ("Asphalt 5 HD") is the result's name, then both without them ("Zuma", "Zuma Deluxe"); the result's name without a
    maker's name in front ("Tom Clancy's Splinter Cell: Chaos Theory"); fuzzy_match. Equally good results are told
    apart by pick_among."""
    def tier(same):
        def hits(term, results):
            wanted, wanted_core = normalize_title(term), core_title(term)
            return [r for r in results if same(wanted, wanted_core, normalize_title(r["name"]), core_title(r["name"]),
                                               normalize_title(OWNER_PREFIX.sub("", r["name"])))]
        return hits

    tiers = (
        tier(lambda wanted, wanted_core, name, core, owned: name == wanted),
        tier(lambda wanted, wanted_core, name, core, owned: wanted_core and name == wanted_core),
        tier(lambda wanted, wanted_core, name, core, owned: wanted_core and core == wanted_core),
        tier(lambda wanted, wanted_core, name, core, owned: owned != name and owned == wanted),
        fuzzy_match,
    )
    for hits in tiers:
        for term, results in searches:
            found = hits(term, results)
            if found:
                return pick_among(sgdb, port, found)
    return None


def search_terms(port):
    """(title terms, the id as a last resort): the title, then the title without a trailing parenthetical."""
    title = port["title"]
    terms = [title]
    bare = re.sub(r"\s*\([^()]*\)\s*$", "", title)
    if bare and bare != title:
        terms.append(bare)
    return terms, " ".join(re.split(r"[-_.\s]+", port["id"])).strip()


def match_game(sgdb, port):
    """A fresh art.json entry from searching SteamGridDB (no icon yet)."""
    title_terms, id_term = search_terms(port)
    for terms in (title_terms, [id_term]):
        searches = [(term, sgdb.search(term)) for term in terms]
        hit = confident_match(sgdb, port, searches)
        if hit:
            return {"status": "auto", "game": hit["id"], "name": hit["name"], "icon": None, "candidates": []}
        candidates = {}  # game id -> (similarity, result)
        for term, results in searches:
            for score, result in ranked(term, results):
                if score > candidates.get(result["id"], (-1.0, None))[0]:
                    candidates[result["id"]] = (score, result)
        if candidates:
            break  # the id only when the title finds nothing
    best = sorted(candidates.values(), key=lambda s: -s[0])[:CANDIDATES]
    return {"status": "review", "game": None, "name": None, "icon": None,
            "candidates": [{"game": r["id"], "name": r["name"]} for _, r in best]}


def pick_icon(sgdb, game):
    """The game's best static icon: HTTPS, square-ish, at most 1 MiB; PNG before JPEG; square, then 256-512 px,
    then highest score. Without one, its best square cover (SteamGridDB's 512x512 and 1024x1024 grids), many games
    having covers but no icon. None when there is neither."""
    def first_small(images):
        for image in images[:10]:
            size = sgdb.size(image["url"])
            if size is not None and size <= ICON_MAX_BYTES:
                return image["url"]
        return None

    for mime in ICON_MIMES:
        icons = [i for i in sgdb.icons(game, mime)
                 if i.get("mime") == mime and str(i.get("url", "")).startswith("https://")
                 and i.get("width") and i.get("height") and 0.8 <= i["width"] / i["height"] <= 1.25]
        icons.sort(key=lambda i: (i["width"] != i["height"], not 256 <= max(i["width"], i["height"]) <= 512,
                                  -(i.get("score") or 0)))
        if found := first_small(icons):
            return found
    grids = [g for g in sgdb.square_grids(game)
             if g.get("mime") in ICON_MIMES and str(g.get("url", "")).startswith("https://")
             and g.get("width") and g.get("width") == g.get("height")]
    grids.sort(key=lambda g: (g["width"] != 512, -(g.get("score") or 0)))
    return first_small(grids)


def art_entry(sgdb, port, entry):
    """The port's art.json entry after this run's lookups."""
    status = entry["status"] if entry else None
    if status == "none" or (status in ART_USED and entry["icon"]):
        return entry
    if status == "reviewed":  # a person chose the game: only fill in its icon
        return {**entry, "name": sgdb.game_name(entry["game"]) or entry["name"], "icon": pick_icon(sgdb, entry["game"])}
    found = match_game(sgdb, port)
    if found["status"] == "auto":
        found["icon"] = pick_icon(sgdb, found["game"])
    return found


def art_problems(art, ids):
    """Mistakes in a hand-edited art.json."""
    if not isinstance(art, dict):
        return [f"{ART.name}: must be an object of port ids"]
    problems = []
    for port_id, entry in art.items():
        where = f"{ART.name}: {port_id}"
        if not isinstance(entry, dict):
            problems.append(f"{where}: must be an object")
            continue
        if port_id not in ids:
            print(f"{where}: not in {PORTS.name}; the next build drops it")
        status, game, icon = entry.get("status"), entry.get("game"), entry.get("icon")
        if status not in ART_STATUSES:
            problems.append(f"{where}: status must be one of {', '.join(ART_STATUSES)}")
        if game is not None and (not isinstance(game, int) or isinstance(game, bool)):
            problems.append(f"{where}: game must be a SteamGridDB game id (a number) or null")
        if status == "reviewed" and game is None:
            problems.append(f"{where}: a reviewed entry needs its game")
        if icon is not None and not (isinstance(icon, str) and icon.startswith("https://")):
            problems.append(f"{where}: icon must be an HTTPS URL or null")
    return problems


def tidy_entry(entry):
    """An art.json entry with every field, in order."""
    return {field: entry.get(field, [] if field == "candidates" else None) for field in ART_FIELDS}


def update_art(ports, own_icon, art, key):
    """(art.json, whether the lookups ran) after looking up the ports that need it; without a key, art.json as it is.
    Ports that have their own icon, or a "none"/"reviewed" entry with its icon, are not looked up."""
    ids = {port["id"] for port in ports}
    art = {i: tidy_entry(e) for i, e in art.items() if i in ids}
    if not key:
        print("SteamGridDB key not set; icons skipped")
        return art, False
    sgdb = SteamGridDB(key)
    todo = [port for port in ports if port["id"] not in own_icon]

    def lookup(port):
        try:
            return art_entry(sgdb, port, art.get(port["id"])), None
        except (OSError, ValueError, KeyError, TypeError) as e:  # URLs and messages only: no request headers
            return None, f"{port['id']}: SteamGridDB lookup failed: {e}"

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(lookup, todo))
    failures = [error for _, error in results if error]
    for port, (entry, _) in zip(todo, results):
        if entry is None or entry == art.get(port["id"]):
            continue
        art[port["id"]] = entry
        print(f"{port['id']}: SteamGridDB {entry['status']}" + (f": {entry['name']}" if entry["name"] else "")
              + ("" if entry["status"] not in ART_USED or entry["icon"] else " (no suitable icon)"))
    for error in failures[:5]:
        print(f"::warning::{error}")
    if len(failures) > 5:
        print(f"::warning::{len(failures) - 5} more SteamGridDB lookups failed; their entries are unchanged")
    return art, True


def art_icons(ports, own_icon, art):
    """manifests.json's "art": port id -> icon URL, for ports without their own icon whose match is used."""
    return {port["id"]: art[port["id"]]["icon"] for port in sorted(ports, key=lambda p: p["id"])
            if port["id"] not in own_icon and port["id"] in art
            and art[port["id"]]["status"] in ART_USED and art[port["id"]]["icon"]}


def art_summary(ports, own_icon, art):
    counts = {status: 0 for status in ART_STATUSES}
    for port in ports:
        if port["id"] not in own_icon and port["id"] in art:
            counts[art[port["id"]]["status"]] += 1
    unmatched = len(ports) - len(own_icon) - sum(counts.values())
    return (", ".join(f"{n} {status}" for status, n in counts.items())
            + f", {len(own_icon)} skipped (own icon)" + (f", {unmatched} not looked up" if unmatched else ""))


def review_markdown(ports, own_icon, art):
    """The ports whose game is unsure, with what to do about them, short enough for an issue; empty when there are
    none."""
    unsure = [port for port in sorted(ports, key=lambda p: p["title"].lower())
              if port["id"] not in own_icon and art.get(port["id"], {}).get("status") == "review"]
    if not unsure:
        return ""
    lines = [
        f"The store's daily build couldn't tell which SteamGridDB game these {len(unsure)} ports are, so PortZone "
        "shows no fallback icon for them yet.",
        "",
        "To settle one, edit its entry in `store/art.json` by pull request:",
        "",
        "- **The right game is known:** set `\"game\"` to its SteamGridDB id (the number in "
        f"`{SGDB_GAME_PAGE}<id>`), `\"status\"` to `\"reviewed\"`, and `\"icon\"` to `null`. The next build picks "
        "its icon.",
        "- **No icon for this port:** set `\"status\"` to `\"none\"`. It is not looked up again.",
        "",
        "A port whose own `portzone.json` or `ports.json` entry gains an `icon` drops off this list by itself.",
        "",
    ]
    for n, port in enumerate(unsure):
        candidates = art[port["id"]]["candidates"]
        found = (", ".join(f"[{c['name']}]({SGDB_GAME_PAGE}{c['game']})" for c in candidates)
                 if candidates else "nothing found")
        line = f"- **{port['title']}** (`{port['id']}`, [repository]({port['url']})): {found}"
        if sum(len(text) + 1 for text in lines) + len(line) > REVIEW_MAX_CHARS - 200:
            lines.append(f"- ...and {len(unsure) - n} more: the other `store/art.json` entries with status `review`.")
            break
        lines.append(line)
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="check only; write nothing")
    parser.add_argument("--review-out", type=Path, metavar="MD",
                        help="write the ports whose SteamGridDB game is unsure here, as Markdown (empty when none)")
    parser.add_argument("--installs-out", type=Path, metavar="MD",
                        help="write the installs that no longer match their releases here, as Markdown (empty when none)")
    args = parser.parse_args()

    index = json.loads(PORTS.read_text())
    errors = schema_errors(PORTS_SCHEMA, index, PORTS.name)
    if errors:
        print("\n".join(f"::error::{e}" for e in errors))
        return 1

    ids = [port["id"] for port in index["ports"]]
    errors += [f"{PORTS.name}: id {i!r} is listed twice" for i in sorted({i for i in ids if ids.count(i) > 1})]
    errors += [f"{INSTALLS.name}/{path.name}: no port {path.stem!r} in {PORTS.name}"
               for path in sorted(INSTALLS.glob("*.json")) if path.stem not in set(ids)]

    packages, manifests = [], {}
    for port in index["ports"]:
        store, path = load_install(port)
        where = f"{INSTALLS.name}/{path.name}"
        if isinstance(store, Exception):
            errors.append(f"{where}: {store}")
            continue
        if store is None:
            continue
        found = schema_errors(PORTZONE_SCHEMA, store, where)
        if found:
            errors += found
            continue
        # "source" is for PortZone 0.1.3 and older: "store draft" keeps a page from dropping the file when the
        # port's repository has none.
        manifests[port["id"]] = {"source": "store draft", "portzone": store}
        platform = store.get("platform", port.get("platform", {}))
        if "switch" not in platform.get("runs_on", ["switch"]):
            print(f"{port['id']}: does not run on the Switch (1); not in sphaira.json")
            continue
        install = sphaira_install(store)
        if install is None:
            print(f"{port['id']}: install steps Sphaira cannot follow (none, several, or a renamed/non-.nro copy); not in sphaira.json")
            continue
        packages.append(sphaira_entry(port, store, install))
    print(f"{len(manifests)} of {len(index['ports'])} ports have an install file; the rest are manual installs")

    try:
        art = json.loads(ART.read_text()) if ART.exists() else {}
        errors += art_problems(art, set(ids))
    except json.JSONDecodeError as e:
        errors.append(f"{ART.name}: {e}")

    for error in errors:
        print(f"::error::{error}")
    if errors or args.check:
        return 1 if errors else 0

    # A port's own icon: its install file's, else its ports.json entry's.
    own_icon = {port["id"] for port in index["ports"]
                if "icon" in port or "icon" in manifests.get(port["id"], {}).get("portzone", {})}
    art, looked_up = update_art(index["ports"], own_icon, art, os.environ.get("SGDB_API_KEY"))
    print(f"SteamGridDB icons: {art_summary(index['ports'], own_icon, art)}")
    icons = art_icons(index["ports"], own_icon, art)

    token = os.environ.get("GITHUB_TOKEN")
    releases_by_repo = {}  # owner/name -> github_releases(); only read for --installs-out
    if args.installs_out:
        repos = sorted({repo_of(port) for port in index["ports"]})
        with ThreadPoolExecutor(max_workers=8) as pool:
            releases_by_repo = dict(zip(repos, pool.map(lambda repo: github_releases(repo, token), repos)))
    try:
        previous = json.loads(MANIFESTS.read_text()).get("dates", {}) if MANIFESTS.exists() else {}
    except json.JSONDecodeError:
        previous = {}
    dates = port_dates(index["ports"], previous, releases_by_repo, int(time.time()))

    if write_if_changed(MANIFESTS, {"format": 1, "manifests": dict(sorted(manifests.items())), "art": icons,
                                    "dates": dates}):
        print(f"wrote {MANIFESTS.name}: {len(manifests)} ports, {len(icons)} fallback icons, "
              f"{sum('updated' in d for d in dates.values())} release dates")
    if write_if_changed(SPHAIRA, {"packages": packages}):
        print(f"wrote {SPHAIRA.name}: {len(packages)} of {len(index['ports'])} ports")
    if write_if_changed(ART, dict(sorted(art.items()))):
        print(f"wrote {ART.name}: {len(art)} ports")
    if args.review_out and looked_up:
        args.review_out.write_text(review_markdown(index["ports"], own_icon, art))
        print(f"wrote {args.review_out}")
    if args.installs_out:
        by_id = {port["id"]: port for port in index["ports"]}
        checked = [pid for pid, entry in manifests.items() if entry["portzone"].get("install", {}).get("steps")]
        problems = {pid: problem for pid in checked
                    if (problem := install_problem(manifests[pid]["portzone"], releases_by_repo[repo_of(by_id[pid])]))}
        for pid, problem in sorted(problems.items()):
            print(f"{pid}: {problem}")
        args.installs_out.write_text(installs_markdown(problems, by_id))
        print(f"installs: {len(checked) - len(problems)} of {len(checked)} match their newest release; wrote {args.installs_out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
