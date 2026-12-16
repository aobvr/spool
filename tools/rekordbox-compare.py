#!/usr/bin/env python3
"""rekordbox-compare: Spool's key analysis against the keys in a rekordbox library (PLAN T3.06, run in T5.02).

It reads the keys rekordbox stored for each track, analyses the same audio files with the Deck's own analysis
(spool_keytool, which runs the Deck's AnalysisService), and reports how often they agree: exactly, a fifth apart,
relative, parallel, or otherwise, for each key profile (EDMA, the default; bgate; Krumhansl), with the MIREX
weighted score (1.0 exact, 0.5 fifth, 0.3 relative, 0.2 parallel). DESIGN 9.8 and 13.6: before any detector's
readout is trusted, it is checked against the user's own rekordbox keys.

It only reads rekordbox data, and never writes it:
  --xml <file>        a collection exported from rekordbox (File > Export Collection in xml format), opened read-only;
  --master-db <file>  rekordbox's master.db, through the pyrekordbox package: the database is first copied to a
                      temporary folder, only the copy is opened, and the copy is deleted afterwards. The report is
                      never written into the database's folder.
It writes only the report (--report, Markdown) and --json, and a temporary list of files for spool_keytool.

  python tools/rekordbox-compare.py --xml collection.xml --limit 100 --report docs/measurements/key-vs-rekordbox.md

Exit codes: 0 report written, 2 a usage or input error.
"""

from __future__ import annotations

import argparse
import json
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.parse
import xml.etree.ElementTree as ElementTree
from dataclasses import dataclass, field
from pathlib import Path

PITCH_NAMES = ["C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"]
LETTERS = {"c": 0, "d": 2, "e": 4, "f": 5, "g": 7, "a": 9, "b": 11}
PROFILES = ["EDMA", "bgate", "Krumhansl"]
DEFAULT_PROFILE = "EDMA"
CATEGORIES = ["exact", "fifth", "relative", "parallel", "other"]
WEIGHTS = {"exact": 1.0, "fifth": 0.5, "relative": 0.3, "parallel": 0.2, "other": 0.0}

REPO = Path(__file__).resolve().parent.parent
# The dev build's keytool: build\dev\tools\spool_keytool.exe on Windows, build/mac-dev/bin/spool_keytool on macOS.
if os.name == "nt":
    DEFAULT_KEYTOOL = REPO / "build" / "dev" / "tools" / "spool_keytool.exe"
else:
    DEFAULT_KEYTOOL = REPO / "build" / "mac-dev" / "bin" / "spool_keytool"


# ---- keys ----

@dataclass(frozen=True)
class Key:
    pitch_class: int  # C = 0 .. B = 11
    minor: bool

    def name(self) -> str:
        return PITCH_NAMES[self.pitch_class] + (" min" if self.minor else " maj")

    def camelot(self) -> tuple[int, str]:
        # DESIGN 9.1's wheel: A minor is 8A, C major is 8B, and a semitone up is 7 steps on.
        number = (7 * self.pitch_class + (5 if self.minor else 8)) % 12
        return (number if number != 0 else 12, "A" if self.minor else "B")

    def camelot_text(self) -> str:
        number, letter = self.camelot()
        return f"{number}{letter}"


def key_from_camelot(number: int, letter: str) -> Key | None:
    if not 1 <= number <= 12 or letter.upper() not in ("A", "B"):
        return None
    minor = letter.upper() == "A"
    for pc in range(12):
        candidate = Key(pc, minor)
        if candidate.camelot()[0] == number:
            return candidate
    return None


def parse_key(text: str | None) -> Key | None:
    """A key as rekordbox writes it ("Am", "F#m", "Bbm", "Db", "E") or as a Camelot code ("8A", "12B"), or a name
    such as "A min" or "C# major". Nothing for anything else."""
    if text is None:
        return None
    t = text.strip().replace("\u266f", "#").replace("\u266d", "b")
    if not t:
        return None
    camelot = re.fullmatch(r"(\d{1,2})\s*([ABab])", t)
    if camelot:
        return key_from_camelot(int(camelot.group(1)), camelot.group(2))
    named = re.fullmatch(r"([A-G])\s*([#B]?)\s*(m|min|minor|maj|major)?", t, re.IGNORECASE)
    if not named:
        return None
    pc = LETTERS[named.group(1).lower()]
    if named.group(2) == "#":
        pc += 1
    elif named.group(2).lower() == "b":
        pc -= 1
    mode = named.group(3)
    minor = mode is not None and mode.lower() in ("m", "min", "minor")
    return Key(pc % 12, minor)


def category(detected: Key, reference: Key) -> str:
    """MIREX's relationship of a detected key to the reference: exact, a perfect fifth either way (one step on the
    Camelot wheel, same letter), relative (same number, other letter), parallel (same tonic, other mode), other."""
    if detected == reference:
        return "exact"
    if detected.minor == reference.minor and (detected.pitch_class - reference.pitch_class) % 12 in (5, 7):
        return "fifth"
    if detected.minor != reference.minor and detected.camelot()[0] == reference.camelot()[0]:
        return "relative"
    if detected.pitch_class == reference.pitch_class:
        return "parallel"
    return "other"


# ---- rekordbox's keys, read-only ----

class InputError(Exception):
    """The library could not be read: the message says why."""


@dataclass
class Track:
    path: Path
    key_text: str
    title: str = ""
    key: Key | None = None


def path_from_location(location: str) -> Path | None:
    """rekordbox's XML Location: "file://localhost/C:/Music/a%20b.wav" (or file:///...)."""
    if not location:
        return None
    parsed = urllib.parse.urlparse(location)
    if parsed.scheme != "file":
        return None
    path = urllib.parse.unquote(parsed.path)
    if re.match(r"^/[A-Za-z]:", path):
        path = path[1:]
    if parsed.netloc and parsed.netloc.lower() != "localhost":
        path = "//" + parsed.netloc + path  # a network share
    return Path(path)


def read_xml(xml_path: Path) -> list[Track]:
    tracks = []
    with open(xml_path, "rb") as f:  # read-only
        data = f.read()
    # rekordbox's export has no document type; one that declares entities is refused rather than expanded.
    if b"<!DOCTYPE" in data or b"<!ENTITY" in data:
        raise InputError(f"{xml_path} declares a document type or entities: not a rekordbox collection export")
    try:
        root = ElementTree.fromstring(data)
    except ElementTree.ParseError as e:
        raise InputError(f"{xml_path} is not XML: {e}") from e
    for element in root.iter("TRACK"):
        if element.get("Location") is None:
            continue  # playlist entries carry only a Key attribute
        path = path_from_location(element.get("Location", ""))
        if path is None:
            continue
        tracks.append(Track(path=path, key_text=element.get("Tonality", "") or "", title=element.get("Name", "") or ""))
    return tracks


def copy_database(db_path: Path, into: Path) -> Path:
    """Copies master.db (with its -wal and -shm files, if any) into a folder; only the copy is ever opened."""
    copy = into / db_path.name
    shutil.copy2(db_path, copy)
    for suffix in ("-wal", "-shm"):
        side = db_path.with_name(db_path.name + suffix)
        if side.exists():
            shutil.copy2(side, into / side.name)
    return copy


def read_master_db(db_path: Path) -> list[Track]:
    try:
        import pyrekordbox  # type: ignore
    except ImportError as e:
        raise InputError("reading master.db needs the pyrekordbox package, which is not installed: export the "
                         "collection from rekordbox as XML (File > Export Collection in xml format) and use --xml") from e
    folder = Path(tempfile.mkdtemp(prefix="spool-rekordbox-copy-"))
    try:
        copy = copy_database(db_path, folder)
        try:
            database = pyrekordbox.Rekordbox6Database(path=str(copy))
        except Exception as e:  # pyrekordbox's own errors: a wrong key, a damaged copy, another version
            raise InputError(f"the copy of {db_path} could not be opened with pyrekordbox: {e}") from e
        tracks = []
        try:
            for content in database.get_content():
                key = getattr(content, "Key", None)
                key_text = getattr(key, "ScaleName", "") if key is not None else ""
                folder_path = getattr(content, "FolderPath", "") or ""
                if folder_path:
                    tracks.append(Track(path=Path(folder_path), key_text=key_text or "", title=getattr(content, "Title", "") or ""))
        finally:
            close = getattr(database, "close", None)
            if close is not None:
                close()
        return tracks
    finally:
        shutil.rmtree(folder, ignore_errors=True)


# ---- the analysis ----

def run_keytool(keytool: Path, files: list[Path]) -> dict[str, dict]:
    """spool_keytool on every file at once; the results by normalised path."""
    with tempfile.TemporaryDirectory(prefix="spool-keytool-") as folder:
        listing = Path(folder) / "files.txt"
        listing.write_text("\n".join(str(f) for f in files) + "\n", encoding="utf-8")
        out = Path(folder) / "keys.json"
        done = subprocess.run([str(keytool), "analyse", "--list", str(listing), "--json", str(out)],
                              capture_output=True, text=True)
        if done.returncode != 0:
            raise InputError(f"spool_keytool failed ({done.returncode}): {done.stderr.strip()}")
        results = json.loads(out.read_text(encoding="utf-8"))
    return {normalised(Path(r["file"])): r for r in results}


def normalised(path: Path) -> str:
    return os.path.normcase(os.path.normpath(str(path)))


@dataclass
class Row:
    track: Track
    detected: dict[str, Key | None] = field(default_factory=dict)
    categories: dict[str, str] = field(default_factory=dict)
    note: str = ""


def compare(tracks: list[Track], results: dict[str, dict]) -> list[Row]:
    rows = []
    for t in tracks:
        row = Row(track=t)
        r = results.get(normalised(t.path))
        if r is None or r.get("state") != "done":
            row.note = (r or {}).get("message", "not analysed")
        elif not r.get("valid"):
            row.note = "no key found (too little pitched material)"
        else:
            for profile in PROFILES:
                k = parse_key(r["keys"][profile]["best"])
                row.detected[profile] = k
                if k is not None and t.key is not None:
                    row.categories[profile] = category(k, t.key)
        rows.append(row)
    return rows


def summary(rows: list[Row]) -> dict[str, dict]:
    out = {}
    for profile in PROFILES:
        counts = {c: 0 for c in CATEGORIES}
        for row in rows:
            c = row.categories.get(profile)
            if c is not None:
                counts[c] += 1
        n = sum(counts.values())
        out[profile] = {
            "tracks": n,
            **counts,
            "exactPercent": 100.0 * counts["exact"] / n if n else 0.0,
            "neighbourPercent": 100.0 * (counts["exact"] + counts["fifth"] + counts["relative"]) / n if n else 0.0,
            "mirexScore": sum(WEIGHTS[c] * counts[c] for c in CATEGORIES) / n if n else 0.0,
        }
    return out


def markdown(source: str, rows: list[Row], totals: dict[str, dict], skipped: dict[str, int], sample: str) -> str:
    lines = ["# Spool's key analysis against rekordbox", "",
             f"Source: {source}. {sample}",
             "Skipped before analysis: " + (", ".join(f"{n} {why}" for why, n in skipped.items() if n) or "none") + ".", "",
             "| Profile | Tracks | Exact | Fifth | Relative | Parallel | Other | Exact (%) | Exact, fifth or relative (%) | MIREX score |",
             "|---|---|---|---|---|---|---|---|---|---|"]
    for profile in PROFILES:
        s = totals[profile]
        label = profile + (" (default)" if profile == DEFAULT_PROFILE else "")
        lines.append(f"| {label} | {s['tracks']} | {s['exact']} | {s['fifth']} | {s['relative']} | {s['parallel']} | "
                     f"{s['other']} | {s['exactPercent']:.1f} % | {s['neighbourPercent']:.1f} % | {s['mirexScore']:.3f} |")
    lines += ["", "| File | rekordbox | " + " | ".join(PROFILES) + " |", "|---|---|" + "---|" * len(PROFILES)]
    for row in rows:
        cells = []
        for profile in PROFILES:
            k = row.detected.get(profile)
            cells.append(f"{k.name()} ({k.camelot_text()}): {row.categories.get(profile, '-')}" if k else (row.note or "-"))
        ref = f"{row.track.key.name()} ({row.track.key.camelot_text()})" if row.track.key else row.track.key_text
        lines.append(f"| {row.track.path.name} | {ref} | " + " | ".join(cells) + " |")
    return "\n".join(lines) + "\n"


def inside(path: Path, folder: Path) -> bool:
    try:
        path.resolve().relative_to(folder.resolve())
        return True
    except ValueError:
        return False


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--xml", type=Path, help="a collection exported from rekordbox as XML")
    source.add_argument("--master-db", type=Path, help="rekordbox's master.db (read through a temporary copy)")
    parser.add_argument("--keytool", type=Path, default=DEFAULT_KEYTOOL, help="spool_keytool.exe (default: %(default)s)")
    parser.add_argument("--limit", type=int, default=0, help="analyse a random sample of this many tracks (0: all)")
    parser.add_argument("--seed", type=int, default=1, help="the sample's seed")
    parser.add_argument("--report", type=Path, help="write the report here (Markdown); default: the standard output")
    parser.add_argument("--json", type=Path, help="write the figures and every track's result here")
    args = parser.parse_args(argv)

    if not args.keytool.exists():
        print(f"no spool_keytool at {args.keytool}: build it first (tools\\build.cmd dev spool_keytool)", file=sys.stderr)
        return 2
    if args.master_db is not None:
        if not args.master_db.is_file():
            print(f"no file {args.master_db}", file=sys.stderr)
            return 2
        for out in (args.report, args.json):
            if out is not None and inside(out, args.master_db.parent):
                print(f"{out} is in rekordbox's folder: write the report elsewhere", file=sys.stderr)
                return 2
        source_text = f"{args.master_db} (read from a temporary copy)"
    elif not args.xml.is_file():
        print(f"no file {args.xml}", file=sys.stderr)
        return 2
    else:
        source_text = str(args.xml)
    try:
        tracks = read_master_db(args.master_db) if args.master_db is not None else read_xml(args.xml)
    except InputError as e:
        print(str(e), file=sys.stderr)
        return 2

    skipped = {"without a key in rekordbox": 0, "with a key that could not be read": 0, "whose file is missing": 0}
    usable = []
    for t in tracks:
        if not t.key_text.strip():
            skipped["without a key in rekordbox"] += 1
            continue
        t.key = parse_key(t.key_text)
        if t.key is None:
            skipped["with a key that could not be read"] += 1
            continue
        if not t.path.is_file():
            skipped["whose file is missing"] += 1
            continue
        usable.append(t)

    sample_text = f"{len(usable)} tracks with a key and a file."
    if args.limit > 0 and len(usable) > args.limit:
        usable = random.Random(args.seed).sample(usable, args.limit)
        sample_text += f" A random sample of {args.limit} (seed {args.seed}) was analysed."
    if not usable:
        print("no track has both a key and an existing file", file=sys.stderr)
        return 2

    try:
        results = run_keytool(args.keytool, [t.path for t in usable])
    except InputError as e:
        print(str(e), file=sys.stderr)
        return 2
    rows = compare(usable, results)
    totals = summary(rows)
    report = markdown(source_text, rows, totals, skipped, sample_text)
    if args.report is not None:
        args.report.write_text(report, encoding="utf-8")
    else:
        sys.stdout.write(report)
    if args.json is not None:
        args.json.write_text(json.dumps({
            "source": source_text,
            "skipped": skipped,
            "summary": totals,
            "tracks": [{
                "file": str(r.track.path),
                "rekordbox": r.track.key_text,
                "reference": r.track.key.name() if r.track.key else None,
                "detected": {p: (k.name() if k else None) for p, k in r.detected.items()},
                "categories": r.categories,
                "note": r.note,
            } for r in rows],
        }, indent=1), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
