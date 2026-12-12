"""Self-test of tools/rekordbox-compare.py (PLAN T3.06), run by ctest as keytool.rekordbox_compare (label deck).

Everything it reads is made here, in the build tree: synthetic chord progressions written as WAV files, a
rekordbox-style collection XML pointing at them, and a dummy master.db. It never touches the user's rekordbox data.
It checks the script's key parsing, Camelot codes and MIREX categories, then runs the script end to end with
spool_keytool, and checks that the master.db route refuses to write into the database's folder and leaves a
database it cannot read untouched.

Exit codes: 0 pass, 1 fail, 77 skipped (spool_keytool is not built in this build tree).
"""

import argparse
import importlib.util
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import urllib.parse
import wave
from pathlib import Path

SKIP = 77
failures = []

# Nothing may be written beside the script in the repository: no bytecode cache for it.
sys.dont_write_bytecode = True


def check(condition, what):
    if not condition:
        failures.append(what)
        print("FAILED:", what)


def progression(path, rate, tonic, minor, cents=0.0, bars=4, bpm=160.0, harmonics=2):
    """I - IV - V - I (or i - iv - V - i), one chord a bar, the root an octave below: 16-bit mono WAV."""
    chords = [[0, 3 if minor else 4, 7], [5, 8 if minor else 9, 12], [7, 11, 14], [0, 3 if minor else 4, 7]]
    bar = int(round(4 * 60.0 / bpm * rate))
    root = 48 + tonic
    samples = [0.0] * (bars * bar + rate // 2)

    def hz(midi):
        return 440.0 * 2.0 ** ((midi - 69) / 12.0 + cents / 1200.0)

    for b in range(bars):
        notes = [(root + chords[b % 4][0] - 12, 0.6)] + [(root + i, 0.3) for i in chords[b % 4]]
        start = b * bar
        for midi, amplitude in notes:
            for k in range(1, harmonics + 1):
                step = 2.0 * math.pi * hz(midi) * k / rate
                a = amplitude / k
                for n in range(bar):
                    ramp = min(1.0, n / 110.0, (bar - n) / 110.0)
                    samples[start + n] += ramp * a * math.sin(step * n)
    peak = max(abs(s) for s in samples)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", int(round(s / peak * 16000))) for s in samples))


def location(path):
    return "file://localhost/" + urllib.parse.quote(str(path).replace("\\", "/"), safe="/:")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--keytool", type=Path, required=True)
    parser.add_argument("--script", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    args = parser.parse_args()
    args.work = args.work.resolve()
    args.script = args.script.resolve()
    if not args.keytool.exists():
        print(f"skipped: {args.keytool} is not built")
        return SKIP

    shutil.rmtree(args.work, ignore_errors=True)
    args.work.mkdir(parents=True)
    # The script's temporary files (the list for spool_keytool, the copy of master.db) go here, in the build tree.
    temp = args.work / "temp"
    temp.mkdir()
    env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp))

    def script(*more):
        return subprocess.run([sys.executable, "-I", "-B", str(args.script), *map(str, more), "--keytool", str(args.keytool)],
                              capture_output=True, text=True, env=env)

    spec = importlib.util.spec_from_file_location("rekordbox_compare", args.script)
    rc = importlib.util.module_from_spec(spec)
    sys.modules["rekordbox_compare"] = rc
    spec.loader.exec_module(rc)

    # ---- keys, Camelot codes, categories ----
    Key = rc.Key
    check(rc.parse_key("Am") == Key(9, True), "Am")
    check(rc.parse_key("8A") == Key(9, True), "8A")
    check(rc.parse_key("12B") == Key(4, False), "12B is E major")
    check(rc.parse_key("F#m") == Key(6, True), "F#m")
    check(rc.parse_key("Bbm") == Key(10, True), "Bbm")
    check(rc.parse_key("bm") == Key(11, True), "bm")
    check(rc.parse_key("Db") == Key(1, False), "Db")
    check(rc.parse_key("A min") == Key(9, True), "A min")
    check(rc.parse_key("c# major") == Key(1, False), "c# major")
    check(rc.parse_key("A Minor") == Key(9, True), "A Minor")
    for bad in ("13A", "0B", "H", "", None, "Am7", "A##"):
        check(rc.parse_key(bad) is None, f"no key in {bad!r}")
    check(Key(9, True).camelot_text() == "8A", "A min is 8A")
    check(Key(0, False).camelot_text() == "8B", "C maj is 8B")
    check(Key(8, True).camelot_text() == "1A", "Ab min is 1A")
    check(Key(4, False).camelot_text() == "12B", "E maj is 12B")
    for pc in range(12):
        for minor in (False, True):
            k = Key(pc, minor)
            check(rc.parse_key(k.camelot_text()) == k, f"{k.name()} through its Camelot code")
            check(rc.parse_key(k.name()) == k, f"{k.name()} through its name")
    a_min = Key(9, True)
    check(rc.category(a_min, a_min) == "exact", "exact")
    check(rc.category(Key(4, True), a_min) == "fifth", "E min against A min is a fifth")
    check(rc.category(Key(2, True), a_min) == "fifth", "D min against A min is a fifth")
    check(rc.category(Key(0, False), a_min) == "relative", "C maj against A min is relative")
    check(rc.category(Key(9, False), a_min) == "parallel", "A maj against A min is parallel")
    check(rc.category(Key(10, True), a_min) == "other", "Bb min against A min is other")
    check(rc.path_from_location("file://localhost/C:/Music/a%20b%23.wav") == Path("C:/Music/a b#.wav"), "Location")

    # ---- end to end, on files made here ----
    rate = 22050
    audio = args.work / "audio"
    audio.mkdir()
    files = {
        "a minor.wav": (9, True, 0.0),
        "e major.wav": (4, False, 0.0),
        "f# minor 19c.wav": (6, True, 19.0),
        "a minor labelled c.wav": (9, True, 0.0),
    }
    for name, (tonic, minor, cents) in files.items():
        progression(audio / name, rate, tonic, minor, cents)
    tracks = [
        ("1", "a minor.wav", "Am"),
        ("2", "e major.wav", "E"),
        ("3", "f# minor 19c.wav", "11A"),
        ("4", "a minor labelled c.wav", "C"),
        ("5", "missing.wav", "Am"),
        ("6", "e major.wav", ""),
    ]
    xml = args.work / "collection.xml"
    lines = ['<?xml version="1.0" encoding="UTF-8"?>', '<DJ_PLAYLISTS Version="1.0.0">',
             '  <PRODUCT Name="rekordbox" Version="6.8.5" Company="AlphaTheta"/>', f'  <COLLECTION Entries="{len(tracks)}">']
    for track_id, name, tonality in tracks:
        lines.append(f'    <TRACK TrackID="{track_id}" Name="{name}" Location="{location(audio / name)}" Tonality="{tonality}"/>')
    lines += ['  </COLLECTION>', '  <PLAYLISTS><NODE Type="0" Name="ROOT" Count="1">',
              '    <NODE Name="set" Type="1" KeyType="0" Entries="1"><TRACK Key="1"/></NODE>', '  </NODE></PLAYLISTS>',
              '</DJ_PLAYLISTS>']
    xml.write_text("\n".join(lines) + "\n", encoding="utf-8")
    xml_bytes = xml.read_bytes()

    report = args.work / "report.md"
    out_json = args.work / "report.json"
    done = script("--xml", xml, "--report", report, "--json", out_json)
    print(done.stdout[-2000:], done.stderr[-2000:])
    check(done.returncode == 0, f"the script ran (exit {done.returncode})")
    check(xml.read_bytes() == xml_bytes, "the collection is unchanged")
    if done.returncode == 0:
        figures = json.loads(out_json.read_text(encoding="utf-8"))
        edma = figures["summary"]["EDMA"]
        check(edma["tracks"] == 4, f"EDMA compared 4 tracks: {edma['tracks']}")
        check(edma["exact"] == 3, f"EDMA exact 3: {edma['exact']}")
        check(edma["relative"] == 1, f"EDMA relative 1: {edma['relative']}")
        check(abs(edma["exactPercent"] - 75.0) < 1e-9, "75 % exact")
        check(abs(edma["neighbourPercent"] - 100.0) < 1e-9, "100 % exact, fifth or relative")
        check(abs(edma["mirexScore"] - 0.825) < 1e-9, f"MIREX 0.825: {edma['mirexScore']}")
        for profile in ("bgate", "Krumhansl"):
            check(figures["summary"][profile]["tracks"] == 4, f"{profile} compared 4 tracks")
        check(figures["skipped"]["whose file is missing"] == 1, "the missing file is skipped")
        check(figures["skipped"]["without a key in rekordbox"] == 1, "the track without a key is skipped")
        by_file = {Path(t["file"]).name: t for t in figures["tracks"]}
        check(by_file["f# minor 19c.wav"]["detected"]["EDMA"] == "F# min", "F# min found at +19 c")
        check(by_file["a minor labelled c.wav"]["categories"]["EDMA"] == "relative", "relative")
        text = report.read_text(encoding="utf-8")
        check("| EDMA (default) | 4 | 3 | 0 | 1 | 0 | 0 | 75.0 % | 100.0 % | 0.825 |" in text, "the report's EDMA row")

    # A random sample of 2.
    sample = script("--xml", xml, "--limit", 2, "--json", out_json)
    check(sample.returncode == 0, "the sample ran")
    if sample.returncode == 0:
        check(json.loads(out_json.read_text(encoding="utf-8"))["summary"]["EDMA"]["tracks"] == 2, "a sample of 2")

    # An XML that declares entities is refused, not expanded.
    bomb = args.work / "entities.xml"
    bomb.write_text('<?xml version="1.0"?><!DOCTYPE x [<!ENTITY a "aaaa">]><DJ_PLAYLISTS/>', encoding="utf-8")
    refused = script("--xml", bomb)
    check(refused.returncode == 2, f"entities refused (exit {refused.returncode})")

    # ---- master.db: never written, never opened in place ----
    rb = args.work / "rekordbox"
    rb.mkdir()
    db = rb / "master.db"
    db.write_bytes(b"not a real database" * 100)
    before = (db.read_bytes(), db.stat().st_mtime_ns)
    inside = script("--master-db", db, "--report", rb / "report.md")
    check(inside.returncode == 2, f"a report in the database's folder is refused (exit {inside.returncode})")
    check(not (rb / "report.md").exists(), "nothing written next to master.db")
    attempt = script("--master-db", db, "--report", args.work / "db-report.md")
    print(attempt.stderr[-1000:])
    check(attempt.returncode == 2, f"an unreadable master.db ends the run cleanly (exit {attempt.returncode})")
    check((db.read_bytes(), db.stat().st_mtime_ns) == before, "master.db is unchanged")
    check(sorted(p.name for p in rb.iterdir()) == ["master.db"], "nothing else in the database's folder")
    copy_into = args.work / "copy"
    copy_into.mkdir()
    copied = rc.copy_database(db, copy_into)
    check(copied == copy_into / "master.db" and copied.read_bytes() == before[0], "the copy is the database's bytes")
    check((db.read_bytes(), db.stat().st_mtime_ns) == before, "master.db is unchanged by the copy")

    check(not any(temp.iterdir()), "no temporary file is left behind")

    print("PASS" if not failures else f"{len(failures)} failure(s)")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
