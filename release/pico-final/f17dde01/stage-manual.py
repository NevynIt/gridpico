"""Stage the exact approved manual with the sealed Shift offline bundle."""
import hashlib
import sys
from pathlib import Path

MANUAL_SHA = "718d654c388d4eafedbb155e79837a9b42669e0ac5d9141235db87586cc78108"
TOOL_PAGES = ("HOME.HTM", "INDEX.HTM", "DIAG.HTM", "FM.HTM")
MANUAL_LINK = b'        <li><a href="MANUAL.HTM"><strong>Pico Manual</strong><span>Set up, route, and play with Gridpico.</span></a></li>\n'


def digest(content):
    return hashlib.sha256(content).hexdigest()


def stage(shift_dir, approved_manual, destination):
    pins = Path(__file__).with_name("shift-stage.sha256").read_text().splitlines()
    assets = {}
    for record in pins:
        expected, name = record.split()
        content = (shift_dir / name).read_bytes()
        if digest(content) != expected:
            raise ValueError(f"Shift asset differs from its seal: {name}")
        assets[name] = content
    if tuple(assets) != (*TOOL_PAGES, "VERSION.TXT"):
        raise ValueError("Unexpected Shift asset order")
    manual = approved_manual.read_bytes()
    if len(manual) != 49546 or digest(manual) != MANUAL_SHA:
        raise ValueError("Manual differs from the approved HTML seal")

    link_anchor = b"      </ul>\n"
    if assets["HOME.HTM"].count(link_anchor) != 1:
        raise ValueError("Expected a single HOME tools list")
    assets["HOME.HTM"] = assets["HOME.HTM"].replace(link_anchor, MANUAL_LINK + link_anchor)
    headers = assets["VERSION.TXT"].splitlines(keepends=True)[:2]
    assets["MANUAL.HTM"] = manual
    assets["VERSION.TXT"] = b"".join(headers) + b"".join(
        f"sha256 {name} {digest(assets[name])}\n".encode("ascii") for name in (*TOOL_PAGES, "MANUAL.HTM")
    )
    needed = sum((len(content) + 511) // 512 for content in assets.values())
    if needed > 759:
        raise ValueError(f"Bundle needs {needed} of 759 FAT12 clusters")

    destination.mkdir()
    for name, content in assets.items():
        (destination / name).write_bytes(content)


if __name__ == "__main__":
    stage(*map(Path, sys.argv[1:]))
