"""Build the SD card layout and PokeMMO-NX-<version>.zip without the game client.

    python tools/prepare_sd.py
    python tools/prepare_sd.py --forwarder <file.nsp>
"""
import argparse
import re
import shutil
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FOLDER = "switch/PokeMMO"

def version():
    makefile = (ROOT / "native/Makefile").read_text(encoding="utf-8")
    return re.search(r"^APP_VERSION\s*:=\s*(\S+)", makefile, re.M).group(1)

NOTICE = """libstdc++.so.6 and libgcc_s.so.1: GCC 12.2.0 runtime libraries for arm64, taken unmodified from Debian 12 ("bookworm"),
packages libstdc++6 and libgcc-s1 12.2.0-14+deb12u1 (source package gcc-12: https://deb.debian.org/debian/pool/main/g/gcc-12/).
License: GNU General Public License version 3 with the GCC Runtime Library Exception
(https://www.gnu.org/licenses/gpl-3.0.txt, https://www.gnu.org/licenses/gcc-exception-3.1.html).
"""

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=ROOT / "artifacts/sdmc")
    parser.add_argument("--nro", type=Path, default=ROOT / "native/PokeMMO.nro")
    parser.add_argument("--forwarder", type=Path, help="home menu launcher (NSP forwarder) to include as PokeMMO-forwarder.nsp")
    args = parser.parse_args()
    if not args.nro.is_file():
        parser.error("Build the NRO first with tools/build.ps1")
    if args.forwarder and not args.forwarder.is_file():
        parser.error(f"Forwarder not found: {args.forwarder}")
    libraries = ROOT / "private/runtime-libs"
    files = {
        "PokeMMO.nro": args.nro,
        "LICENSE": ROOT / "LICENSE",
        "THIRD-PARTY-NOTICES.md": ROOT / "THIRD-PARTY-NOTICES.md",
    }
    for name in ("libstdc++.so.6", "libgcc_s.so.1"):
        source = libraries / name
        if not source.is_file():
            parser.error(f"Missing {name}. Run python tools/fetch_runtime_libs.py first.")
        files[f"isolate-root/lib/{name}"] = source
    if args.forwarder:
        files["PokeMMO-forwarder.nsp"] = args.forwarder

    root = args.output / FOLDER
    game = root / "isolate-root/game"
    roms = game / "roms"
    if game.exists() and (any(entry != roms for entry in game.iterdir()) or (roms.exists() and any(roms.iterdir()))):
        parser.error("Game files already in the output folder. Use --output with an empty directory.")
    roms.mkdir(parents=True, exist_ok=True)
    for name, source in files.items():
        target = root / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    notice = "isolate-root/lib/NOTICE.txt"
    (root / notice).write_bytes(NOTICE.encode("utf-8"))

    # Only package the files above, even if an old build left other files in the output folder.
    release = args.output.parent / f"PokeMMO-NX-{version()}.zip"
    with zipfile.ZipFile(release, "w", zipfile.ZIP_DEFLATED) as archive:
        for name in sorted([*files, notice, "isolate-root/game/roms/"]):
            archive.write(root / name, f"{FOLDER}/{name}")
    print("Release archive:", release, release.stat().st_size, "bytes")
    print("SD card layout:", args.output.resolve(), "- copy its contents to the SD card root.")

if __name__ == "__main__":
    main()
