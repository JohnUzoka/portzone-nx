#!/usr/bin/env python3
"""Checks PortZone's Switch 2 .nro without a Switch 2, as far as files can tell:
- libounce's startup mark: an OUN0 record (platform 2, version 1) among the records after MOD0 in the NRO's first
  page, which ounce-hbmenu reads to accept the .nro without its "built for the Switch 1" warning;
- the assets: ASET with a JPEG icon and a 0x4000-byte NACP whose first title is PortZone;
- the link map: libounce and the Switch 2 portlibs (OunceVK) are linked, and nothing from libnx, Switch 1 Mesa
  (portlibs/switch's libEGL, libglapi, libdrm_nouveau) or deko3d.
Usage: scripts/check-switch2-nro.py build_switch2/portzone-switch2.nro --link-map build_switch2/portzone-switch2.map
"""
import argparse
import struct
import sys
from pathlib import Path

PAGE = 0x1000


def check_startup(nro: bytes) -> str:
    # NRO start: 4 bytes, then the MOD0 offset (from the start); the NRO header (NRO0) at 0x10.
    if len(nro) < PAGE or nro[0x10:0x14] != b"NRO0":
        raise ValueError("not an NRO (no NRO0 header)")
    mod0 = struct.unpack_from("<I", nro, 4)[0]
    if mod0 + 0x1C > PAGE or nro[mod0:mod0 + 4] != b"MOD0":
        raise ValueError(f"no MOD0 at 0x{mod0:x}")
    # 12-byte records follow MOD0's 0x1C bytes: libnx's LNY0/LNY1/LNY2, then libounce's OUN0.
    at = mod0 + 0x1C
    while at + 12 <= PAGE:
        magic = nro[at:at + 4]
        if magic == b"OUN0":
            platform, version = struct.unpack_from("<II", nro, at + 4)
            if (platform, version) != (2, 1):
                raise ValueError(f"OUN0 platform {platform} version {version}, expected platform 2 version 1")
            return f"OUN0 at 0x{at:x} (MOD0 at 0x{mod0:x}): platform 2, version 1"
        if not magic.startswith(b"LNY"):
            break
        at += 12
    raise ValueError("no OUN0 after MOD0: ounce-hbmenu would warn that it was built for the Switch 1")


def check_assets(nro: bytes) -> str:
    nro_size = struct.unpack_from("<I", nro, 0x18)[0]
    if nro[nro_size:nro_size + 4] != b"ASET":
        raise ValueError(f"no ASET after the NRO (at 0x{nro_size:x})")
    icon_offset, icon_size, nacp_offset, nacp_size, romfs_offset, romfs_size = struct.unpack_from(
        "<QQQQQQ", nro, nro_size + 8)
    icon = nro[nro_size + icon_offset:nro_size + icon_offset + icon_size]
    if len(icon) != icon_size or not icon.startswith(b"\xff\xd8\xff"):
        raise ValueError("the icon is missing or not a JPEG")
    nacp = nro[nro_size + nacp_offset:nro_size + nacp_offset + nacp_size]
    if nacp_size != 0x4000 or len(nacp) != nacp_size:
        raise ValueError(f"NACP is 0x{nacp_size:x} bytes, expected 0x4000")
    title = nacp[:0x200].split(b"\0", 1)[0].decode("utf-8", "replace")
    if title != "PortZone":
        raise ValueError(f"NACP title is {title!r}, expected 'PortZone'")
    version = nacp[0x3060:0x3070].split(b"\0", 1)[0].decode("ascii", "replace")
    if romfs_size == 0:
        raise ValueError("no RomFS")
    return f"ASET: JPEG icon {icon_size} bytes, NACP 0x4000 ('{title}' {version}), RomFS {romfs_size} bytes"


def check_link_map(text: str) -> str:
    text = text.replace("\\", "/")
    forbidden = ["/libnx/", "/portlibs/switch/lib/libEGL.a", "/portlibs/switch/lib/libglapi.a",
                 "/portlibs/switch/lib/libdrm_nouveau.a", "libdeko3d", "libglfw3.a"]
    for path in forbidden:
        if path in text:
            line = next(line.strip() for line in text.splitlines() if path in line)
            raise ValueError(f"link map has {path}: {line}")
    for path in ["/libounce/lib/", "/portlibs/switch2/lib/"]:
        if path not in text:
            raise ValueError(f"link map has nothing from {path}")
    switch2 = sorted({line.split("(")[0].strip().split()[-1] for line in text.splitlines()
                      if "/portlibs/switch2/lib/" in line and ".a(" in line})
    return "link map: libounce and " + ", ".join(Path(p).name for p in switch2) + \
        "; nothing from libnx, Switch 1 Mesa, GLFW or deko3d"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("nro", type=Path)
    parser.add_argument("--link-map", type=Path, required=True)
    args = parser.parse_args()
    nro = args.nro.read_bytes()
    try:
        results = [check_startup(nro), check_assets(nro),
                   check_link_map(args.link_map.read_text(errors="replace"))]
    except ValueError as error:
        print(f"FAIL {args.nro}: {error}", file=sys.stderr)
        return 1
    print(f"PASS {args.nro} ({len(nro):,} bytes)")
    for result in results:
        print("  " + result)
    return 0


if __name__ == "__main__":
    sys.exit(main())
