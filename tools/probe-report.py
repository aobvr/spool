#!/usr/bin/env python3
r"""Summarise the Spool probe's logs for docs\measurements\fl-26.2.md (PLAN T1.13, DESIGN 13.2 and
Appendix B). Python 3.12, standard library only.

The probe (plugins\probe) writes one JSON object per line to
%LOCALAPPDATA%\Spool\probe\<yyyymmdd-hhmmss>-p<pid>-<kind>-<instance>.jsonl (or %SPOOL_PROBE_DIR%).
Every line has "t" (steady clock, ns), "e" (the event), "tid" (thread id) and "msg" (1 on JUCE's
message thread). This tool turns the logs of an FL session into one table section per measurement,
and analyses the session's WAV files (FL's exports and the probe's input captures).

Commands:
  summary [PATH ...] [--since T] [--until T] [--out FILE]
        the measurement tables, from every *.jsonl under PATH (default: the probe's log folder).
        T is HH:MM[:SS] on the day of the logs, or an ISO date and time.
  wav FILE [--bpm B] [--threshold X]
        length, head silence, last sound and clicks of a WAV (FL's exports: M3, M5, M7, M27)
  splice CAPTURE.wav (--log LOG | --loop-samples L --first F) [--passes N] [--search S]
        how alike consecutive loop passes are in a probe capture (M4's splice residual)
  make-clicks OUT.wav --bpm B --bars N [--rate R]
        the looping test clip for tests\fl\probe_master.flp
  check PATH --kinds K[,K] --events E[,E]
        assertions on a folder of logs; exit 1 on a problem (ctest: probe.report.validator-logs)
  selftest [--dir D]
        this tool's own test, on synthetic logs and WAVs written to a temporary folder inside D
        (default: the system's temporary folder) and removed afterwards (ctest: probe.report.selftest,
        with D in the build tree)

The logs can be read while the probes still write them (during the FL session): a last line that
is still being written is left out.
"""

from __future__ import annotations

import argparse
import array
import collections
import datetime as dt
import json
import math
import os
import re
import statistics
import struct
import sys
import tempfile
from pathlib import Path

FORMAT_VERSION = 1
TICKS = (96, 960)                 # FL's PPQ settings worth testing for quantisation
SILENCE = 1.0e-4                  # -80 dBFS
CLICK_THRESHOLD = 0.15            # -16.5 dBFS, as the probe's own detector (support\Clicks.h)
LIFECYCLE = ("construct", "destruct", "prepare", "release", "reset", "nonrt", "getState", "setState",
             "getTail", "latency", "layout", "program", "presLatency", "componentHandler",
             "hostApplication")
EDITOR_EVENTS = ("editorOpen", "editorClose", "fileDragEnter", "filesDropped", "textDragEnter",
                 "textDropped", "dragStart", "dragEnd")
STEM_RE = re.compile(r"^(?P<stem>.+?)(?:\.(?P<part>\d+))?\.jsonl$")


# =================================================================================================
# Loading

class Instance:
    """One probe instance: the lines of all its log files (rotated parts merged), in time order."""

    def __init__(self, stem: str):
        self.stem = stem
        self.files: list[Path] = []
        self.events: list[dict] = []
        self.malformed = 0
        self.header: dict = {}
        self.anchor_t = 0
        self.anchor_local: dt.datetime | None = None
        self.threads: dict[int, dict] = {}
        self.blocks: list[dict] = []
        self.by_type: dict[str, list[dict]] = collections.defaultdict(list)

    @property
    def kind(self) -> str:
        return self.header.get("kind") or ("instrument" if "-instrument-" in self.stem else "effect")

    @property
    def number(self) -> int:
        return int(self.header.get("inst", 0))

    @property
    def pid(self) -> int:
        return int(self.header.get("pid", 0))

    def tag(self, t: int | None = None) -> str:
        """The Tag parameter's text at time t (the last change before it), or '-'."""
        text = "-"
        for e in self.by_type.get("param", []):
            if e.get("id") == "tag" and (t is None or e["t"] <= t):
                text = e.get("text", "-")
        return text

    @property
    def label(self) -> str:
        tag = self.tag()
        return f"{self.kind} #{self.number} (pid {self.pid}{', tag ' + tag if tag != '-' else ''})"

    def local(self, t: int) -> dt.datetime | None:
        if self.anchor_local is None:
            return None
        return self.anchor_local + dt.timedelta(microseconds=(t - self.anchor_t) / 1000.0)

    def clock(self, t: int) -> str:
        when = self.local(t)
        return when.strftime("%H:%M:%S.%f")[:-3] if when else f"{t / 1e9:.3f}"

    def t_of(self, when: dt.datetime) -> int:
        return self.anchor_t + int((when - self.anchor_local).total_seconds() * 1e9)

    def index(self):
        """Sorts the lines and builds the per-type lists; marks every line with the sample rate
        of the last prepare before it (blocks carry no rate of their own)."""
        self.__dict__.pop("_transport", None)   # analyses cached by transport() and render_segments()
        self.__dict__.pop("_renders", None)
        self.events.sort(key=lambda e: e["t"])
        opens = [e for e in self.events if e.get("e") == "open"]
        if opens:
            self.header = opens[0]
            self.anchor_t = int(opens[0]["t"])
            try:
                self.anchor_local = dt.datetime.fromisoformat(opens[0]["local"])
            except (KeyError, ValueError):
                self.anchor_local = None
        self.blocks = []
        self.by_type = collections.defaultdict(list)
        rate = None
        for e in self.events:
            kind = e.get("e")
            if kind == "prepare" and isinstance(e.get("sr"), (int, float)) and e["sr"] > 0:
                rate = float(e["sr"])
            e["_sr"] = rate or 48000.0
            e["_srKnown"] = rate is not None
            if kind == "block":
                self.blocks.append(e)
            elif kind == "thread":
                self.threads[e.get("of")] = e
            self.by_type[kind].append(e)

    def thread_name(self, tid: int) -> str:
        return (self.threads.get(tid) or {}).get("name", "")


def is_fl_main_window(cls: str, title: str) -> bool:
    return "FL Studio" in title or cls.startswith("TFruityLoops")


class Session:
    def __init__(self, instances: list[Instance], unreadable: dict[str, int] | None = None,
                 unopened: dict[str, str] | None = None):
        self.unreadable = unreadable or {}   # files with no readable line: stem -> malformed lines
        self.unopened = unopened or {}       # files that could not be read: name -> why
        self.instances = sorted(instances, key=lambda i: (i.events[0]["t"] if i.events else 0, i.stem))
        starts = [i.events[0]["t"] for i in self.instances if i.events]
        self.t0 = min(starts) if starts else 0
        # FL's main window and the thread that owns it, per process (M1, M28)
        self.main_threads: dict[int, set[int]] = collections.defaultdict(set)
        self.window_titles: dict[int, collections.Counter] = collections.defaultdict(collections.Counter)
        # M28: the titles of the windows the message thread owns, read on that thread both ways
        # (msgWindows lines): pid -> (thread, class, GetWindowText, InternalGetWindowText) -> lines
        self.message_titles: dict[int, collections.Counter] = collections.defaultdict(collections.Counter)
        # ... and the threads that logged them, from every msgWindows line, an empty list included
        # (a message thread that owns no visible titled window): pid -> threads
        self.message_threads: dict[int, set[int]] = collections.defaultdict(set)
        for inst in self.instances:
            for e in inst.by_type.get("windows", []):
                for w in e.get("list", []):
                    title, cls = w.get("title", ""), w.get("cls", "")
                    self.window_titles[inst.pid][(cls, title)] += 1
                    if is_fl_main_window(cls, title):
                        self.main_threads[inst.pid].add(w.get("of"))
            for e in inst.by_type.get("msgWindows", []):
                if isinstance(e.get("tid"), int):
                    self.message_threads[inst.pid].add(e["tid"])
                for w in e.get("list", []):
                    key = (e.get("tid"), w.get("cls", ""), w.get("get", ""), w.get("internal", ""))
                    self.message_titles[inst.pid][key] += 1

    def rel(self, t: int) -> str:
        return f"{(t - self.t0) / 1e9:.3f}"

    def thread(self, inst: Instance, tid: int, msg: int | None = None) -> str:
        parts = [str(tid)]
        name = inst.thread_name(tid)
        if name:
            parts.append(f"'{name}'")
        if tid in self.main_threads.get(inst.pid, set()):
            parts.append("[FL main window]")
        if msg:
            parts.append("[message]")
        return " ".join(parts)


def default_log_dir() -> Path:
    if os.environ.get("SPOOL_PROBE_DIR"):
        return Path(os.environ["SPOOL_PROBE_DIR"])
    local = os.environ.get("LOCALAPPDATA")
    return Path(local) / "Spool" / "probe" if local else Path(".")


def find_logs(paths) -> list[Path]:
    files: list[Path] = []
    for p in paths or [default_log_dir()]:
        p = Path(p)
        if p.is_dir():
            files += sorted(p.glob("*.jsonl"))
        elif p.is_file():
            files.append(p)
    return files


def parse_when(text: str, day: dt.date) -> dt.datetime:
    if re.fullmatch(r"\d{1,2}:\d{2}(:\d{2}(\.\d+)?)?", text):
        parts = [float(x) for x in text.split(":")]
        while len(parts) < 3:
            parts.append(0.0)
        seconds = parts[0] * 3600 + parts[1] * 60 + parts[2]
        return dt.datetime.combine(day, dt.time()) + dt.timedelta(seconds=seconds)
    return dt.datetime.fromisoformat(text)


def load(paths, since: str | None = None, until: str | None = None) -> Session:
    instances: dict[str, Instance] = {}
    unopened: dict[str, str] = {}
    for f in find_logs(paths):
        events, malformed = [], 0
        try:
            with open(f, encoding="utf-8", errors="replace") as handle:
                for line in handle:
                    # A probe that is still loaded may be writing its last line; the writer writes
                    # whole lines, so a line without its newline is left out.
                    if not line.endswith("\n"):
                        continue
                    line = line.strip()
                    if not line:
                        continue
                    try:
                        e = json.loads(line)
                    except json.JSONDecodeError:
                        malformed += 1
                        continue
                    if not isinstance(e, dict) or "e" not in e or not isinstance(e.get("t"), int):
                        malformed += 1
                        continue
                    events.append(e)
        except OSError as error:
            unopened[f.name] = error.strerror or str(error)
            continue
        m = STEM_RE.match(f.name)
        stem = m.group("stem") if m else f.stem
        inst = instances.setdefault(stem, Instance(stem))
        inst.files.append(f)
        inst.events += events
        inst.malformed += malformed
    for inst in instances.values():
        inst.index()
        if (since or until) and inst.anchor_local is not None:
            day = inst.anchor_local.date()
            lo = inst.t_of(parse_when(since, day)) if since else -(1 << 62)
            hi = inst.t_of(parse_when(until, day)) if until else (1 << 62)
            keep = {"open", "ptab", "thread", "windows", "msgWindows"}
            inst.events = [e for e in inst.events if lo <= e["t"] <= hi or e["e"] in keep]
            inst.index()
    return Session([i for i in instances.values() if i.events],
                   {i.stem: i.malformed for i in instances.values() if not i.events}, unopened)


# =================================================================================================
# Helpers

def table(headers, rows) -> list[str]:
    def cell(value):
        return str(value).replace("|", "\\|").replace("\n", " ")
    out = ["| " + " | ".join(headers) + " |", "|" + "|".join("---" for _ in headers) + "|"]
    for row in rows:
        out.append("| " + " | ".join(cell(c) for c in row) + " |")
    if not rows:
        out.append("| " + " | ".join(["(none)"] + [""] * (len(headers) - 1)) + " |")
    return out


def beats_per_sample(b: dict) -> float:
    return b["bpm"] / 60.0 / b["_sr"]


def fmt(x, digits=3) -> str:
    if x is None:
        return "-"
    if isinstance(x, float):
        if math.isinf(x) or math.isnan(x):
            return str(x)
        return f"{x:.{digits}f}"
    return str(x)


def median(values):
    return statistics.median(values) if values else None


def snap16(beats: float) -> float:
    """A loop length within 0.001 beat of a 16th-note multiple, snapped to it (DESIGN 6.6.4)."""
    snapped = round(beats * 4.0) / 4.0
    return snapped if abs(beats - snapped) < 0.001 else beats


def summary_of(values) -> str:
    if not values:
        return "-"
    return f"n={len(values)} min={fmt(min(values))} median={fmt(median(values))} max={fmt(max(values))}"


# =================================================================================================
# Transport, from the blocks

def transport(inst: Instance) -> dict:
    """Starts, stops, PPQ jumps (wraps and seeks), steady-play residuals and tempo steps."""
    cached = inst.__dict__.get("_transport")
    if cached is not None:
        return cached
    result = {"starts": [], "stops": [], "jumps": [], "residuals": [], "tempo_steps": [],
              "stopped": [], "playing": []}
    inst._transport = result
    prev = None
    for b in inst.blocks:
        playing = bool(b.get("play"))
        (result["playing"] if playing else result["stopped"]).append(b)
        if playing and (prev is None or not prev.get("play")):
            result["starts"].append(b)
        if prev is not None and prev.get("play") and not playing:
            result["stops"].append(b)
        if (prev is not None and playing and prev.get("play") and "ppq" in b and "ppq" in prev
                and "bpm" in prev and prev["n"] > 0):
            per = beats_per_sample(prev)
            expected = prev["ppq"] + prev["n"] * per
            jump = b["ppq"] - expected
            bpm = b.get("bpm", prev["bpm"])
            threshold = max(0.010 * bpm / 60.0, 2.5 / TICKS[0])  # DESIGN 6.6.5's seek threshold
            if abs(jump) > threshold:
                result["jumps"].append(classify_jump(b, prev, expected, jump))
            else:
                result["residuals"].append(jump / per)
        if prev is not None and "bpm" in b and "bpm" in prev and b["bpm"] != prev["bpm"]:
            result["tempo_steps"].append({"block": b, "delta": b["bpm"] - prev["bpm"]})
        prev = b
    return result


def classify_jump(b: dict, prev: dict, expected: float, jump: float) -> dict:
    per = beats_per_sample(b if "bpm" in b else prev)
    info = {"block": b, "prev": prev, "expected": expected, "reported": b["ppq"], "jump": jump,
            "length": None, "kind": "", "overshoot": None, "loop": b.get("loop")}
    if jump > 0:
        info["kind"] = "forward jump (seek)"
        return info
    length = snap16(expected - b["ppq"])
    info["length"] = length
    loop = b.get("loop")
    if loop and abs(length - (loop[1] - loop[0])) < 0.05:
        overshoot = (b["ppq"] - loop[0]) / per
        info["overshoot"] = overshoot
        info["kind"] = "wrap, block split at the loop start" if abs(overshoot) < 0.01 else "wrap inside a block"
    else:
        info["kind"] = "backward jump (wrap or seek; no loop points)"
        # A loop start on the 16th-note grid explains the reported PPQ as start + overshoot.
        start = math.floor(b["ppq"] * 4.0 + 1e-9) / 4.0
        info["overshoot"] = (b["ppq"] - start) / per
    return info


def loop_start_of(jump: dict) -> float:
    loop = jump.get("loop")
    if loop:
        return loop[0]
    return math.floor(jump["reported"] * 4.0 + 1e-9) / 4.0


# =================================================================================================
# Renders (offline flag, and blocks arriving faster than real time)

def is_pause(prev: dict, b: dict) -> bool:
    duration = prev["n"] / prev["_sr"]
    return (b["t"] - prev["t"]) / 1e9 - duration > max(0.25, 4 * duration)


def render_segments(inst: Instance) -> list[dict]:
    """Runs of blocks with the offline flag, and runs arriving at least 1.5x faster than the wall
    clock over 2 s of audio (DESIGN 6.8.4's detectors 1 and 3). A pause in the calls splits a run,
    so a window never measures across one."""
    cached = inst.__dict__.get("_renders")
    if cached is not None:
        return cached
    blocks = inst.blocks
    fast = [False] * len(blocks)
    lo, audio = 0, 0.0
    for hi, b in enumerate(blocks):
        if hi > 0 and is_pause(blocks[hi - 1], b):
            lo, audio = hi, 0.0
        audio += b["n"] / b["_sr"]
        while lo < hi and audio - blocks[lo]["n"] / blocks[lo]["_sr"] >= 2.0:
            audio -= blocks[lo]["n"] / blocks[lo]["_sr"]
            lo += 1
        wall = (b["t"] - blocks[lo]["t"]) / 1e9 + b["n"] / b["_sr"]
        if audio >= 2.0 and wall > 0 and audio / wall >= 1.5:
            for k in range(lo, hi + 1):
                fast[k] = True
    segments = []
    current = None
    for k, b in enumerate(blocks):
        marked = bool(b.get("off")) or fast[k]
        if not marked or (k > 0 and is_pause(blocks[k - 1], b)):
            current = None
        if not marked:
            continue
        if current is None:
            current = {"blocks": []}
            segments.append(current)
        current["blocks"].append(b)
    out = []
    for s in segments:
        bs = s["blocks"]
        audio = sum(b["n"] / b["_sr"] for b in bs)
        wall = (bs[-1]["t"] - bs[0]["t"]) / 1e9 + bs[-1]["n"] / bs[-1]["_sr"]
        out.append({
            "first": bs[0], "last": bs[-1], "count": len(bs), "samples": sum(b["n"] for b in bs),
            "audio": audio, "wall": wall, "factor": audio / wall if wall > 0 else float("inf"),
            "offline": sum(1 for b in bs if b.get("off")) / len(bs),
            "message": sum(1 for b in bs if b.get("msg")) / len(bs),
            "sizes": collections.Counter(b["n"] for b in bs).most_common(6),
            "threads": collections.Counter(b["tid"] for b in bs),
        })
    inst._renders = out
    return out


def near(inst: Instance, t: int, before_s: float, after_s: float, kinds=LIFECYCLE) -> list[dict]:
    lo, hi = t - int(before_s * 1e9), t + int(after_s * 1e9)
    return [e for e in inst.events if lo <= e["t"] <= hi and e["e"] in kinds]


def describe_near(session: Session, inst: Instance, t: int, events: list[dict]) -> str:
    parts = []
    for e in events:
        extra = ""
        if e["e"] == "nonrt":
            extra = f" v={e.get('v')}{' per-block' if e.get('pb') else ''}"
        elif e["e"] == "prepare":
            extra = f" {fmt(e.get('sr'), 0)} Hz max {e.get('max')} off={e.get('off')}"
        elif e["e"] == "latency":
            extra = f" {e.get('smp')} smp"
        parts.append(f"{e['e']}{extra} {(e['t'] - t) / 1e6:+.1f} ms on {session.thread(inst, e['tid'], e.get('msg'))}")
    return "; ".join(parts) if parts else "-"


# =================================================================================================
# Clicks, notes, parameters, MIDI

def click_offsets(inst: Instance) -> list[dict]:
    """Each click found in the effect's input, placed against the effect's own PPQ: the distance in
    samples from the nearest beat and bar line (M3, M20)."""
    out = []
    bar_beats = 4.0
    for e in inst.events:
        if e["e"] == "block" and e.get("tsn") and e.get("tsd"):
            bar_beats = e["tsn"] * 4.0 / e["tsd"]
        if e["e"] != "click" or "ppq" not in e or "bpm" not in e or not e.get("play"):
            continue
        per = e["bpm"] / 60.0 / e["_sr"]
        ppq = e["ppq"] + (e["smp"] - e["bs"]) * per
        beat = (ppq - round(ppq)) / per
        bar = (ppq - round(ppq / bar_beats) * bar_beats) / per
        peak = abs(e.get("pk", 0.0)) or 1.0
        spread = (abs(e.get("pre", 0.0)) + abs(e.get("post", 0.0))) / peak
        out.append({"event": e, "ppq": ppq, "beat": beat, "bar": bar, "impulse": spread < 0.01})
    return out


def note_placement(inst: Instance) -> dict:
    """Note-ons of the instrument: their distance from FL's tick grid in samples, and the sample
    intervals between repeats of each note (M4: are notes placed on whole samples?)."""
    pending: list[dict] = []
    notes = []
    for e in inst.events:
        if e["e"] == "midi":
            b = e.get("b", [])
            if len(b) >= 3 and (b[0] & 0xF0) == 0x90 and b[2] > 0:
                pending.append(e)
        elif e["e"] == "block" and pending:
            for m in [m for m in pending if m["bs"] == e["smp"]]:
                notes.append((m, e))
            pending = [m for m in pending if m["bs"] != e["smp"]]
    tick_error = {t: [] for t in TICKS}
    intervals: dict[int, list[int]] = collections.defaultdict(list)
    last_at: dict[int, tuple] = {}
    for m, b in notes:
        at = m["bs"] + m["o"]
        if "ppq" in b and "bpm" in b:
            per = beats_per_sample(b)
            ppq = b["ppq"] + m["o"] * per
            for t in TICKS:
                tick_error[t].append((ppq - round(ppq * t) / t) / per)
        note = m["b"][1]
        key = (note,)
        if key in last_at and at > last_at[key][0] and b.get("play"):
            intervals[note].append(at - last_at[key][0])
        last_at[key] = (at,)
    return {"count": len(notes), "tick_error": tick_error, "intervals": intervals}


def midi_summary(inst: Instance) -> dict:
    kinds = collections.Counter()
    bends = []
    controllers = collections.Counter()
    for e in inst.by_type.get("midi", []):
        b = e.get("b", [])
        if not b:
            continue
        status = b[0] & 0xF0
        name = {0x80: "note off", 0x90: "note on", 0xA0: "poly pressure", 0xB0: "controller",
                0xC0: "program", 0xD0: "channel pressure", 0xE0: "pitch bend"}.get(status, "other")
        if status == 0x90 and len(b) >= 3 and b[2] == 0:
            name = "note off"
        kinds[name] += 1
        if status == 0xE0 and len(b) >= 3:
            bends.append((e["t"], (b[1] | (b[2] << 7)) - 8192))
        if status == 0xB0 and len(b) >= 2:
            controllers[b[1]] += 1
    return {"kinds": kinds, "bends": bends, "controllers": controllers}


def parameter_changes(inst: Instance) -> dict:
    table_by_index = {e.get("i"): e for e in inst.by_type.get("ptab", [])}
    changes: dict[int, list[dict]] = collections.defaultdict(list)
    for e in inst.by_type.get("param", []):
        if not e.get("st"):
            changes[e["i"]].append(e)
    return {"ptab": table_by_index, "changes": changes,
            "restored": sum(1 for e in inst.by_type.get("param", []) if e.get("st")),
            "gestures": len(inst.by_type.get("gesture", []))}


def process_gaps(inst: Instance, minimum_s: float = 0.1) -> list[dict]:
    """Pauses between process calls longer than minimum_s and four block lengths (M6: smart
    disable stops a plugin's processing)."""
    gaps = []
    for prev, b in zip(inst.blocks, inst.blocks[1:]):
        duration = prev["n"] / prev["_sr"]
        gap = (b["t"] - prev["t"]) / 1e9 - duration
        if gap > max(minimum_s, 4 * duration):
            gaps.append({"prev": prev, "next": b, "gap": gap})
    return gaps


# =================================================================================================
# The summary: one section per measurement of DESIGN Appendix B

def section_files(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        lost = sum(e.get("n", 0) for e in inst.by_type.get("lost", []))
        guessed = sum(1 for b in inst.blocks if not b["_srKnown"])
        rows.append([", ".join(f.name for f in inst.files), inst.label, inst.header.get("exe", "?"),
                     inst.clock(inst.events[0]["t"]), inst.clock(inst.events[-1]["t"]), len(inst.events),
                     len(inst.blocks), lost, inst.malformed, "yes" if inst.by_type.get("close") else "NO",
                     guessed])
    out = ["## Logs", ""] + table(
        ["files", "instance", "host", "first", "last", "lines", "blocks", "lost", "malformed", "closed",
         "blocks before any prepare"], rows) + [""]
    for stem, malformed in session.unreadable.items():
        out.append(f"- {stem}: no readable line ({malformed} malformed)")
    for name, why in session.unopened.items():
        out.append(f"- {name}: could not be read ({why})")
    return out + ([""] if session.unreadable or session.unopened else [])


def section_m1(session: Session) -> list[str]:
    out = ["## M1 Threads of the lifecycle and state calls; does FL render on its main thread?", ""]
    for inst in session.instances:
        rows = []
        for kind in LIFECYCLE:
            counts = collections.Counter((e["tid"], e.get("msg", 0)) for e in inst.by_type.get(kind, []))
            for (tid, msg), n in sorted(counts.items()):
                rows.append([kind, session.thread(inst, tid, msg), n])
        for label, offline in (("process (realtime)", 0), ("process (offline flag)", 1)):
            counts = collections.Counter((b["tid"], b.get("msg", 0)) for b in inst.blocks
                                         if bool(b.get("off")) == bool(offline))
            for (tid, msg), n in counts.most_common(6):
                rows.append([label, session.thread(inst, tid, msg), n])
        out += [f"### {inst.label}", ""] + table(["call", "thread", "count"], rows) + [""]
    main = {pid: sorted(t) for pid, t in session.main_threads.items()}
    out.append(f"FL's main window is owned by thread(s): "
               f"{main if main else 'not seen (no FL Studio window in the window snapshots)'}.")
    for inst in session.instances:
        for s in render_segments(inst):
            on_main = sum(n for tid, n in s["threads"].items() if tid in session.main_threads.get(inst.pid, set()))
            out.append(f"- {inst.label}: render from {inst.clock(s['first']['t'])}: {s['count']} blocks, "
                       f"{s['message'] * 100:.0f}% on the message thread, {on_main * 100 / s['count']:.0f}% on "
                       f"FL's main-window thread.")
    return out + [""]


def section_m2(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        tr = transport(inst)
        stopped = tr["stopped"]
        if not inst.blocks:
            continue
        runs, current = [], []
        for b in inst.blocks:
            if not b.get("play"):
                current.append(b)
            elif current:
                runs.append(current)
                current = []
        if current:
            runs.append(current)
        rates = []
        for run in runs:
            wall = (run[-1]["t"] - run[0]["t"]) / 1e9
            if wall > 0.5:
                rates.append(len(run) / wall)
        moves = [abs(b["ppq"] - a["ppq"]) for run in runs for a, b in zip(run, run[1:]) if "ppq" in a and "ppq" in b]
        n = len(stopped) or 1
        rows.append([inst.label, len(stopped), len(runs), fmt(median(rates), 1) if rates else "-",
                     f"{sum(1 for b in stopped if 'bpm' in b) * 100 / n:.0f}%",
                     f"{sum(1 for b in stopped if 'ppq' in b) * 100 / n:.0f}%",
                     fmt(max(moves), 6) if moves else "-",
                     f"{sum(1 for b in stopped if b.get('nopos')) * 100 / n:.0f}%"])
    return ["## M2 Process calls and transport data while stopped", ""] + table(
        ["instance", "stopped blocks", "stopped stretches", "calls/s while stopped", "tempo valid",
         "PPQ valid", "largest PPQ move while stopped", "no position"], rows) + [""]


def section_m3_m20(session: Session) -> list[str]:
    out = ["## M3, M20 Latency compensation and the PPQ a latent plugin sees", "",
           "First block after each transport start (PPQ as reported; latency as applied):", ""]
    rows = []
    for inst in session.instances:
        for b in transport(inst)["starts"]:
            rows.append([inst.clock(b["t"]), inst.label, fmt(b.get("ppq"), 6), fmt(b.get("bpm"), 3),
                         b.get("lat"), b.get("hs"), b["n"]])
    rows.sort(key=lambda r: r[0])
    out += table(["time", "instance", "PPQ", "BPM", "latency (smp)", "host samples", "block"], rows) + [""]
    out += ["Clicks found in an effect probe's input, against that probe's own PPQ (in samples; + is late):", ""]
    rows = []
    for inst in session.instances:
        clicks = click_offsets(inst)
        if not clicks:
            continue
        starts = [b["t"] for b in transport(inst)["starts"]]
        groups = collections.defaultdict(list)
        for c in clicks:
            k = max((i for i, s in enumerate(starts) if c["event"]["t"] >= s), default=0)
            groups[k].append(c)
        for k, group in sorted(groups.items()):
            beat = [c["beat"] for c in group]
            bar = [c["bar"] for c in group]
            rows.append([inst.label, inst.clock(group[0]["event"]["t"]), len(group), fmt(median(beat), 2),
                         f"{fmt(min(beat), 2)} .. {fmt(max(beat), 2)}", fmt(median(bar), 2),
                         f"{sum(1 for c in group if c['impulse']) * 100 / len(group):.0f}%"])
    out += table(["detector", "from", "clicks", "median from beat", "range", "median from bar",
                  "single-sample impulses"], rows)
    latency = []
    for inst in session.instances:
        for e in inst.by_type.get("latency", []):
            latency.append([inst.clock(e["t"]), inst.label, e.get("smp"), e.get("why")])
    out += ["", "Latency settings over time:", ""] + table(["time", "instance", "samples", "why"], sorted(latency))
    return out + [""]


def section_m4(session: Session) -> list[str]:
    out = ["## M4 Song-loop and pattern wraps; note placement", ""]
    rows = []
    for inst in session.instances:
        tr = transport(inst)
        first_wrap_t = None
        for j in tr["jumps"]:
            b = j["block"]
            if j["jump"] < 0 and first_wrap_t is None:
                first_wrap_t = b["t"]
            rows.append([inst.clock(b["t"]), inst.label, j["kind"], fmt(j["expected"], 6), fmt(j["reported"], 6),
                         fmt(j["length"], 4), fmt(j["overshoot"], 2),
                         f"{j['loop'][0]}..{j['loop'][1]}" if j["loop"] else "none", "on" if b.get("cyc") else "off"])
        if first_wrap_t is not None:
            before = [b for b in tr["playing"] if b["t"] < first_wrap_t]
            had = any(b.get("loop") for b in before)
            out.append(f"- {inst.label}: loop points {'were' if had else 'were NOT'} reported before the first "
                       f"backward jump.")
    out += [""] + table(["time", "instance", "jump", "expected PPQ", "reported PPQ", "length (beats)",
                         "past the loop start (smp)", "loop points", "cycle flag"], rows) + [""]
    for inst in session.instances:
        placement = note_placement(inst)
        if not placement["count"]:
            continue
        out.append(f"### Note-ons of {inst.label}: {placement['count']}")
        out.append("")
        for ticks, errors in placement["tick_error"].items():
            out.append(f"- distance from the {ticks}-PPQ tick grid (samples): {summary_of(errors)}")
        for note, gaps in sorted(placement["intervals"].items()):
            common = collections.Counter(gaps).most_common(4)
            out.append(f"- note {note}: intervals between repeats (samples, count): {common}")
        out.append("")
    return out


def section_m5(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        for e in inst.by_type.get("latency", []):
            seconds = e.get("smp", 0) / e["sr"] if e.get("sr") else None
            after = [x for x in near(inst, e["t"], 0.0, 3.0) if x is not e and x["e"] != "latency"]
            rows.append([inst.clock(e["t"]), inst.label, e.get("smp"), fmt(seconds, 3), e.get("why"),
                         session.thread(inst, e["tid"], e.get("msg")), describe_near(session, inst, e["t"], after)])
    return ["## M5 Large reported latencies on the Master; what FL does next", ""] + table(
        ["time", "instance", "samples", "seconds", "why", "thread", "lifecycle calls in the next 3 s"],
        rows) + ["", "For the export side, run `probe-report.py wav` on each exported file.", ""]


def section_m6(session: Session) -> list[str]:
    out = ["## M6 Tail queries and smart disable", "", "getTailSamples calls:", ""]
    rows = []
    for inst in session.instances:
        for e in inst.by_type.get("getTail", []):
            context = [x["e"] for x in near(inst, e["t"], 1.0, 0.0) if x is not e and x["e"] != "getTail"]
            rows.append([inst.clock(e["t"]), inst.label, e.get("sec"), session.thread(inst, e["tid"], e.get("msg")),
                         ", ".join(context[-3:]) or "-"])
    out += table(["time", "instance", "seconds answered", "thread", "lifecycle calls in the second before"], rows)
    out += ["", "Pauses in process calls (longer than 100 ms and four blocks):", ""]
    rows = []
    for inst in session.instances:
        for g in process_gaps(inst):
            p, n = g["prev"], g["next"]
            rows.append([inst.clock(p["t"]), inst.label, fmt(g["gap"], 3), "yes" if p.get("act") else "no",
                         "playing" if p.get("play") else "stopped", "playing" if n.get("play") else "stopped"])
    out += table(["from", "instance", "pause (s)", "output sounding before", "before", "after"], rows)
    return out + [""]


def section_m7(session: Session) -> list[str]:
    out = ["## M7 Exports: the offline flag, first and last calls, block sizes, presentation latency", ""]
    rows = []
    for inst in session.instances:
        for s in render_segments(inst):
            f, l = s["first"], s["last"]
            rows.append([inst.label, f"{inst.clock(f['t'])} .. {inst.clock(l['t'])}", s["count"],
                         f"{s['offline'] * 100:.0f}%", fmt(s["factor"], 1), fmt(s["audio"], 2),
                         f"{fmt(f.get('ppq'), 4)} .. {fmt(l.get('ppq'), 4)}",
                         ", ".join(f"{n}x{c}" for n, c in s["sizes"]),
                         ", ".join(session.thread(inst, t) for t in s["threads"])])
    out += table(["instance", "time", "blocks", "offline flag", "x real time", "audio (s)", "PPQ first..last",
                  "block sizes (size x count)", "threads"], rows)
    rows = []
    for inst in session.instances:
        for e in inst.by_type.get("presLatency", []):
            rows.append([inst.clock(e["t"]), inst.label, "output" if e.get("dir") == 1 else "input", e.get("bus"),
                         e.get("smp"), session.thread(inst, e["tid"], e.get("msg"))])
    out += ["", "Presentation latency (VST3 IAudioPresentationLatency):", ""] + table(
        ["time", "instance", "direction", "bus", "samples", "thread"], rows)
    return out + [""]


def section_m11(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        m = midi_summary(inst)
        if not m["kinds"]:
            continue
        bends = [v for _, v in m["bends"]]
        rows.append([inst.label, dict(m["kinds"]), summary_of(bends) if bends else "-",
                     dict(m["controllers"].most_common(8))])
    return ["## M11 MIDI reaching the generator (Main pitch arrives as pitch bend?)", ""] + table(
        ["instance", "events", "pitch bend (offset from centre)", "controllers (number: count)"], rows) + [""]


def section_m12(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        p = parameter_changes(inst)
        for index, changes in sorted(p["changes"].items()):
            row = p["ptab"].get(index, {})
            values = [c["v"] for c in changes]
            rows.append([inst.label, index, row.get("id", changes[0].get("id")), row.get("vst", "?"), len(changes),
                         inst.clock(changes[0]["t"]), inst.clock(changes[-1]["t"]),
                         f"{fmt(min(values), 3)} .. {fmt(max(values), 3)}",
                         ", ".join(sorted({session.thread(inst, c['tid'], c.get('msg')) for c in changes}))])
    return ["## M12 Parameter changes (not from a state restore): which index and VST3 ID an automation link drives",
            ""] + table(["instance", "index", "id", "VST3 ParamID", "changes", "first", "last", "values", "threads"],
                        rows) + [""]


def section_m15(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        tr = transport(inst)
        playing = [b for b in tr["playing"] if "ppq" in b]
        if not playing:
            continue
        aligned = {t: sum(1 for b in playing if abs(b["ppq"] * t - round(b["ppq"] * t)) < 1e-6) * 100 / len(playing)
                   for t in TICKS}
        steps = [abs(s["delta"]) for s in tr["tempo_steps"]]
        residuals = tr["residuals"]
        off_grid = sum(1 for r in residuals if abs(r) > 0.01)
        rows.append([inst.label, len(playing), f"{aligned[96]:.0f}%", f"{aligned[960]:.0f}%",
                     f"{off_grid} of {len(residuals)}", fmt(max((abs(r) for r in residuals), default=0.0), 2),
                     len(steps), len({b['bpm'] for b in playing if 'bpm' in b}),
                     summary_of(steps) if steps else "-"])
    return ["## M15 Tempo automation: steps per block; is the PPQ quantised to ticks?", ""] + table(
        ["instance", "playing blocks", "PPQ on 96-PPQ ticks", "on 960-PPQ ticks",
         "blocks whose PPQ is off the running count (>0.01 smp)", "largest such offset (smp)", "tempo changes",
         "distinct tempos", "tempo step size (BPM)"], rows) + [""]


def section_m17(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        calls = inst.by_type.get("getState", [])
        if not calls:
            continue
        intervals = [(b["t"] - a["t"]) / 1e9 for a, b in zip(calls, calls[1:])]
        rows.append([inst.label, len(calls), sum(1 for c in calls if c.get("play")), summary_of(intervals),
                     summary_of([c.get("size", 0) for c in calls]),
                     ", ".join(sorted({session.thread(inst, c['tid'], c.get('msg')) for c in calls}))])
    return ["## M17 getState calls (autosave)", ""] + table(
        ["instance", "calls", "during playback", "interval (s)", "size (bytes)", "threads"], rows) + [""]


def section_m25(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        tr = transport(inst)
        moments = [("start", b) for b in tr["starts"]] + [("stop", b) for b in tr["stops"]]
        moments += [(j["kind"], j["block"]) for j in tr["jumps"]]
        for what, b in sorted(moments, key=lambda m: m[1]["t"]):
            events = near(inst, b["t"], 1.0, 1.0, ("reset", "prepare", "release", "nonrt"))
            rows.append([inst.clock(b["t"]), inst.label, what, describe_near(session, inst, b["t"], events)])
    return ["## M25 setProcessing(false) and setActive around transport starts, stops and seeks", "",
            "JUCE turns setProcessing(false) into reset() and does nothing visible for setProcessing(true); "
            "setActive is prepare (true) and release (false).", ""] + table(
        ["time", "instance", "transport", "reset / prepare / release / setupProcessing within 1 s"], rows) + [""]


def section_m26(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        for s in render_segments(inst):
            f, l = s["first"], s["last"]
            start = near(inst, f["t"], 3.0, 0.5, ("prepare", "release", "reset", "nonrt", "getTail"))
            end = near(inst, l["t"], 0.0, 3.0, ("prepare", "release", "reset", "nonrt", "getTail"))
            rows.append([inst.label, inst.clock(f["t"]), describe_near(session, inst, f["t"], start),
                         describe_near(session, inst, l["t"], end)])
    return ["## M26 setupProcessing and setActive at render start and end", "",
            "setupProcessing shows as a setNonRealtime call (nonrt) that is not JUCE's per-block one.", ""] + table(
        ["instance", "render start", "calls around the start", "calls after the end"], rows) + [""]


def section_m28(session: Session) -> list[str]:
    out = ["## M28 Track names sent to the probe; FL's main window title", ""]
    rows = []
    for inst in session.instances:
        for e in inst.by_type.get("track", []):
            rows.append([inst.clock(e["t"]), inst.label, e.get("name"), e.get("argb", "-"),
                         session.thread(inst, e["tid"], e.get("msg"))])
        for e in inst.by_type.get("hostName", []):
            rows.append([inst.clock(e["t"]), inst.label, f"(host name) {e.get('name')}", "-",
                         session.thread(inst, e["tid"], e.get("msg"))])
    out += table(["time", "instance", "name", "colour ARGB", "thread"], rows) + ["", "Window titles seen:", ""]
    rows = [[pid, cls, title, n] for pid, titles in session.window_titles.items()
            for (cls, title), n in titles.most_common(12)]
    out += table(["pid", "class", "title", "snapshots"], rows)
    out += ["", "Titles of the windows the message thread owns, read there both ways: GetWindowText sends "
            "WM_GETTEXT to the window (what the Deck would call on that thread); InternalGetWindowText reads "
            "the text Windows stores (the snapshots above):", ""]
    rows = []
    for pid, titles in session.message_titles.items():
        for (tid, cls, get, internal), n in titles.most_common(12):
            owner = f"{tid} [FL main window]" if tid in session.main_threads.get(pid, set()) else tid
            rows.append([pid, owner, cls, get, internal, "yes" if get == internal else "NO", n])
    out += table(["pid", "thread", "class", "GetWindowText", "InternalGetWindowText", "same", "snapshots"], rows)
    return out + [""] + main_window_titles(session) + [""]


def main_window_titles(session: Session) -> list[str]:
    """M28's answer for each FL process: FL's main window title read with GetWindowText on the
    message thread, against InternalGetWindowText."""
    out = []
    for pid in sorted(set(session.message_threads) | set(session.message_titles) | set(session.main_threads)):
        titles = session.message_titles.get(pid) or collections.Counter()
        message = sorted(t for t in session.message_threads.get(pid, set()) | {tid for (tid, *_rest) in titles}
                         if isinstance(t, int))
        if not message:
            out.append(f"- pid {pid}: no window titles from the message thread in these logs (they are logged "
                       f"once a probe's log is open, then when they change).")
            continue
        main = sorted({(get, internal) for (tid, cls, get, internal) in titles
                       if is_fl_main_window(cls, internal or get)})
        if not main:
            # Not in the message thread's lists, which may be empty: the window snapshots say whose it is.
            owners = sorted(t for t in session.main_threads.get(pid, set()) if isinstance(t, int))
            elsewhere = [tid for tid in owners if tid not in message]
            unlisted = [tid for tid in owners if tid in message]
            if elsewhere:
                out.append(f"- pid {pid}: FL's main window belongs to thread {elsewhere}, not to the message thread "
                           f"{message}: GetWindowText there would have to wait for that thread.")
            if unlisted:
                out.append(f"- pid {pid}: FL's main window belongs to the message thread {unlisted}, but it is not in "
                           f"that thread's logged window lists (more than 24 windows, or not visible then).")
            if not owners:
                out.append(f"- pid {pid}: no FL main window in this process's window lists (message thread "
                           f"{message}).")
            continue
        for get, internal in main:
            if get == internal:
                out.append(f"- pid {pid}: FL's main window, read on the message thread: GetWindowText and "
                           f"InternalGetWindowText both give '{get}'.")
            else:
                out.append(f"- pid {pid}: FL's main window, read on the message thread: GetWindowText gives "
                           f"'{get}', InternalGetWindowText '{internal}'.")
    return out


def section_m16(session: Session) -> list[str]:
    rows = []
    for inst in session.instances:
        for kind in EDITOR_EVENTS:
            for e in inst.by_type.get(kind, []):
                detail = e.get("items") or e.get("file") or ""
                if kind == "dragStart":
                    detail = f"{e.get('file')} ok={e.get('ok')}"
                rows.append([inst.clock(e["t"]), inst.label, kind, detail])
    rows.sort(key=lambda r: r[0])
    return ["## M16 Drops on the probe's window and drags out of it", ""] + table(
        ["time", "instance", "event", "items"], rows) + [""]


SECTIONS = (section_files, section_m1, section_m2, section_m3_m20, section_m4, section_m5, section_m6,
            section_m7, section_m11, section_m12, section_m15, section_m16, section_m17, section_m25,
            section_m26, section_m28)


def summary(session: Session) -> str:
    out = [f"# Probe report ({len(session.instances)} instances)", ""]
    for section in SECTIONS:
        out += section(session)
    return "\n".join(out) + "\n"


# =================================================================================================
# WAV files

def read_wav(path) -> tuple[int, int, array.array]:
    """(rate, channels, interleaved samples as floats). PCM 16/24/32-bit and float 32/64-bit, plain
    or WAVE_FORMAT_EXTENSIBLE. A data chunk whose size was never patched is read to the end."""
    data = Path(path).read_bytes()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError(f"{path}: not a WAV file")
    pos, fmt_chunk, payload = 12, None, None
    while pos + 8 <= len(data):
        cid = data[pos:pos + 4]
        size = struct.unpack_from("<I", data, pos + 4)[0]
        if cid == b"fmt ":
            fmt_chunk = data[pos + 8:pos + 8 + size]
        elif cid == b"data":
            end = pos + 8 + size if size and pos + 8 + size <= len(data) else len(data)
            payload = data[pos + 8:end]
            break
        pos += 8 + size + (size & 1)
    if fmt_chunk is None or payload is None:
        raise ValueError(f"{path}: no fmt or data chunk")
    tag, channels, rate, _, block_align, bits = struct.unpack_from("<HHIIHH", fmt_chunk, 0)
    if tag == 0xFFFE and len(fmt_chunk) >= 26:
        tag = struct.unpack_from("<H", fmt_chunk, 24)[0]
    payload = payload[:len(payload) - len(payload) % block_align]
    if tag == 3 and bits == 32:
        samples = array.array("f")
        samples.frombytes(payload)
        return rate, channels, array.array("d", samples)
    if tag == 3 and bits == 64:
        samples = array.array("d")
        samples.frombytes(payload)
        return rate, channels, samples
    if tag == 1 and bits == 16:
        ints = array.array("h")
        ints.frombytes(payload)
        return rate, channels, array.array("d", (v / 32768.0 for v in ints))
    if tag == 1 and bits == 24:
        wide = bytearray(len(payload) // 3 * 4)
        wide[1::4], wide[2::4], wide[3::4] = payload[0::3], payload[1::3], payload[2::3]
        ints = array.array("i")
        ints.frombytes(bytes(wide))
        return rate, channels, array.array("d", (v / 2147483648.0 for v in ints))
    if tag == 1 and bits == 32:
        ints = array.array("i")
        ints.frombytes(payload)
        return rate, channels, array.array("d", (v / 2147483648.0 for v in ints))
    raise ValueError(f"{path}: unsupported WAV format {tag} with {bits} bits")


def write_wav(path, rate: int, channels: int, samples) -> None:
    """A float32 WAV."""
    body = array.array("f", samples).tobytes()
    header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + len(body), b"WAVE", b"fmt ", 16, 3, channels, rate,
                         rate * channels * 4, channels * 4, 32, b"data", len(body))
    Path(path).write_bytes(header + body)


def channel(samples, channels: int, index: int = 0):
    return samples[index::channels] if channels > 1 else samples


def find_clicks(x, threshold: float = CLICK_THRESHOLD, window: int = 16, refractory: int = 256) -> list[dict]:
    """The probe's own click detector (plugins\\probe\\support\\Clicks.h), on a whole signal."""
    clicks = []
    n = len(x)
    chunk = 4096
    i = 0
    while i < n:
        block = x[i:i + chunk]
        if max(block) < threshold and -min(block) < threshold:
            i += chunk
            continue
        end = min(n, i + chunk)
        while i < end:
            if abs(x[i]) >= threshold:
                peak = i
                for j in range(i + 1, min(n, i + window + 1)):
                    if abs(x[j]) > abs(x[peak]):
                        peak = j
                clicks.append({"at": peak, "peak": x[peak], "before": x[peak - 1] if peak > 0 else 0.0,
                               "after": x[peak + 1] if peak + 1 < n else 0.0})
                i = peak + refractory
            else:
                i += 1
        i = max(i, end)
    return clicks


def sounding_range(samples) -> tuple[int | None, int | None]:
    """The first and last sample (interleaved index) louder than -80 dBFS."""
    n = len(samples)
    chunk = 8192
    first = last = None
    for start in range(0, n, chunk):
        block = samples[start:start + chunk]
        if max(block) > SILENCE or -min(block) > SILENCE:
            for k, v in enumerate(block):
                if abs(v) > SILENCE:
                    first = start + k
                    break
            break
    for start in range(((n - 1) // chunk) * chunk if n else 0, -1, -chunk):
        block = samples[start:start + chunk]
        if block and (max(block) > SILENCE or -min(block) > SILENCE):
            for k in range(len(block) - 1, -1, -1):
                if abs(block[k]) > SILENCE:
                    last = start + k
                    break
            break
    return first, last


def analyse_wav(path, bpm: float | None = None, threshold: float = CLICK_THRESHOLD) -> dict:
    rate, channels, samples = read_wav(path)
    frames = len(samples) // channels
    first, last = sounding_range(samples)
    x = channel(samples, channels)
    clicks = find_clicks(x, threshold)
    result = {"rate": rate, "channels": channels, "frames": frames, "seconds": frames / rate,
              "peak": max((abs(v) for v in (max(samples, default=0.0), min(samples, default=0.0)))),
              "first_sound": None if first is None else first // channels,
              "last_sound": None if last is None else last // channels, "clicks": clicks, "grid": None}
    if bpm and clicks:
        spacing = 60.0 * rate / bpm
        origin = clicks[0]["at"]
        deviations = [c["at"] - origin - round((c["at"] - origin) / spacing) * spacing for c in clicks]
        result["grid"] = {"spacing": spacing, "first_click": origin,
                          "first_click_beats": origin / spacing, "deviations": deviations}
    return result


def wav_report(path, info: dict) -> str:
    out = [f"## {Path(path).name}", "",
           f"- {info['rate']} Hz, {info['channels']} channels, {info['frames']} frames ({info['seconds']:.3f} s), "
           f"peak {info['peak']:.4f}",
           f"- first sound at frame {info['first_sound']}"
           + (f" ({info['first_sound'] / info['rate'] * 1000:.1f} ms)" if info["first_sound"] is not None else ""),
           f"- last sound at frame {info['last_sound']}"
           + (f" ({info['last_sound'] / info['rate']:.3f} s); {info['frames'] - 1 - info['last_sound']} frames of "
              f"silence after it" if info["last_sound"] is not None else ""),
           f"- clicks: {len(info['clicks'])}"]
    if info["grid"]:
        g = info["grid"]
        out.append(f"- first click at frame {g['first_click']} ({g['first_click_beats']:.4f} beats of "
                   f"{g['spacing']:.3f} frames); the other clicks against that grid (frames): "
                   f"{summary_of(g['deviations'][1:])}")
    rows = [[c["at"], f"{c['at'] / info['rate']:.6f}", f"{c['peak']:.4f}", f"{c['before']:.4f}", f"{c['after']:.4f}"]
            for c in info["clicks"][:16]]
    return "\n".join(out + [""] + table(["frame", "seconds", "peak", "before", "after"], rows)) + "\n"


# =================================================================================================
# Splices between loop passes (M4, DESIGN 6.6.4)

def pass_starts_from_log(log_path, capture_id: int | None = None) -> tuple[list[float], float]:
    """The fractional capture frames at which loop passes start, from the probe's block records:
    each backward PPQ jump inside the capture, moved back by how far past the loop start the block
    began. Returns (starts, rate)."""
    session = load([log_path])
    for inst in session.instances:
        captures = inst.by_type.get("capStart", [])
        if capture_id is not None:
            captures = [c for c in captures if c.get("id") == capture_id]
        if not captures:
            continue
        cap = captures[0]
        stops = [s for s in inst.by_type.get("capStop", []) if s.get("id") == cap.get("id")]
        end = stops[0]["smp"] if stops else 1 << 62
        starts = []
        for j in transport(inst)["jumps"]:
            b = j["block"]
            if j["jump"] >= 0 or not (cap["smp"] <= b["smp"] < end) or b["t"] < cap["t"]:
                continue
            per = beats_per_sample(b)
            starts.append(b["smp"] - (b["ppq"] - loop_start_of(j)) / per - cap["smp"])
        return starts, float(cap.get("sr", 48000.0))
    raise ValueError(f"{log_path}: no capture found")


def splice_analysis(x, starts: list[float], rate: float, window_ms: float = 50.0, windows: int = 8,
                    search: int = 2) -> list[dict]:
    """For each pair of consecutive passes: the jump (whole samples, within +/-search of the
    measured period) that best matches the two passes over `windows` windows of window_ms, its
    normalised correlation and residual, and a parabolic sub-sample estimate of the best jump."""
    length = max(1, int(rate * window_ms / 1000.0))
    results = []
    for a, b in zip(starts, starts[1:]):
        period = b - a
        base = round(period)
        offsets = [int(round(a)) + int(k * (period - length) / max(1, windows)) for k in range(windows)]
        scores = {}
        for shift in range(base - search, base + search + 1):
            num = e1 = e2 = residual = 0.0
            for o in offsets:
                for i in range(o, o + length):
                    if i + shift >= len(x) or i < 0:
                        continue
                    u, v = x[i], x[i + shift]
                    num += u * v
                    e1 += u * u
                    e2 += v * v
                    residual += (u - v) * (u - v)
            c = num / math.sqrt(e1 * e2) if e1 > 0 and e2 > 0 else 0.0
            scores[shift] = (c, 10.0 * math.log10(residual / e1) if residual > 0 and e1 > 0 else -math.inf)
        best = max(scores, key=lambda s: scores[s][0])
        fraction = 0.0
        if best - 1 in scores and best + 1 in scores:
            y0, y1, y2 = scores[best - 1][0], scores[best][0], scores[best + 1][0]
            denominator = y0 - 2 * y1 + y2
            fraction = 0.5 * (y0 - y2) / denominator if denominator != 0 else 0.0
        results.append({"start": a, "period": period, "best": best, "c": scores[best][0],
                        "residual_db": scores[best][1], "estimate": best + fraction,
                        "fixed": scores.get(base, (0.0, 0.0))})
    return results


# =================================================================================================
# The looping test clip

def make_clicks(bpm: float, bars: int, rate: int) -> list[float]:
    """Stereo frames: a one-sample click on every beat (-3 dBFS on the bar, -6 dBFS otherwise) on
    whole samples of this file, over a 997 Hz tone at -26 dBFS, which stays under the click
    threshold. Played as a loop by FL, its passes start wherever FL places them, so a capture shows
    whether consecutive passes are sample-identical (M4) and where the clicks land (M20)."""
    spacing = 60.0 * rate / bpm
    frames = int(round(bars * 4 * spacing))
    samples = [0.0] * (2 * frames)
    for i in range(frames):
        v = 0.05 * math.sin(2 * math.pi * 997.0 * i / rate)
        samples[2 * i] = samples[2 * i + 1] = v
    for beat in range(bars * 4):
        i = int(round(beat * spacing))
        if i < frames:
            click = 0.7 if beat % 4 == 0 else 0.5
            samples[2 * i] += click
            samples[2 * i + 1] += click
    return samples


# =================================================================================================
# Checks (ctest)

def check(paths, kinds: list[str], events: list[str]) -> list[str]:
    problems = []
    session = load(paths)
    for stem, malformed in session.unreadable.items():
        problems.append(f"{stem}: no readable line ({malformed} malformed)")
    for name, why in session.unopened.items():
        problems.append(f"{name}: could not be read ({why})")
    if not session.instances:
        return problems + [f"no probe logs in {[str(p) for p in paths]}"]
    for kind in kinds:
        instances = [i for i in session.instances if i.kind == kind]
        if not instances:
            problems.append(f"no {kind} log")
            continue
        seen = set()
        for inst in instances:
            seen |= set(inst.by_type)
        for e in events:
            if e not in seen:
                problems.append(f"{kind}: no '{e}' line in {len(instances)} log(s)")
    for inst in session.instances:
        if inst.malformed:
            problems.append(f"{inst.stem}: {inst.malformed} malformed lines")
        if inst.header.get("fmt") != FORMAT_VERSION:
            problems.append(f"{inst.stem}: format {inst.header.get('fmt')} (expected {FORMAT_VERSION})")
        if not inst.by_type.get("close"):
            problems.append(f"{inst.stem}: no close line (the writer did not finish)")
        lost = sum(e.get("n", 0) for e in inst.by_type.get("lost", []))
        if lost:
            problems.append(f"{inst.stem}: {lost} events lost")
        for prev, b in zip(inst.blocks, inst.blocks[1:]):
            if b["smp"] != prev["smp"] + prev["n"] and b["smp"] != 0:
                problems.append(f"{inst.stem}: block at {b['smp']} after {prev['smp']}+{prev['n']}")
                break
        for b in inst.blocks:
            if b.get("n", -1) < 0 or "op" not in b or "lat" not in b:
                problems.append(f"{inst.stem}: incomplete block line {b}")
                break
    return problems


# =================================================================================================
# Self-test

class FakeProbe:
    """Writes a log as the probe's writer would, for the self-test."""

    def __init__(self, folder: Path, pid: int, kind: str, number: int, t0: int, local: str, part: int = 1):
        self.stem = f"20261210-140000-p{pid}-{kind}-{number}"
        name = self.stem + (f".{part}" if part > 1 else "") + ".jsonl"
        self.handle = open(folder / name, "w", encoding="utf-8")
        self.pid, self.kind, self.number = pid, kind, number
        self.emit("open", t0, 999, 0, fmt=FORMAT_VERSION, utc=local + "Z", local=local, pid=pid,
                  exe="C:\\Program Files\\Image-Line\\FL Studio 2026\\FL64.exe", host="FL Studio", kind=kind,
                  inst=number, plugin=f"Spool Probe {kind} (dev)", version="0.1.0", juce="JUCE v9.0.7",
                  stem=self.stem, part=part)

    def emit(self, e: str, t: int, tid: int, msg: int, **fields):
        line = {"t": int(t), "e": e, "tid": tid, "msg": msg}
        line.update(fields)
        self.handle.write(json.dumps(line) + "\n")

    def close(self, t: int):
        self.emit("close", t, 999, 0, events=0, lost=0, perBlockNonrt=0)
        self.handle.close()


def selftest(directory: str | None = None) -> int:
    """Runs on synthetic logs and WAVs in a temporary folder made inside `directory` (ctest gives
    one in the build tree) or, without it, in the system's temporary folder; removed afterwards."""
    failures = []

    def expect(condition: bool, what: str):
        if not condition:
            failures.append(what)

    rate, bpm = 48000.0, 140.0
    per = bpm / 60.0 / rate                     # beats per sample
    bar = 4.0 / per                             # 82285.714 samples
    sec = 1_000_000_000
    main, audio_a, audio_b, saver = 1000, 2000, 2004, 3000

    work = None
    if directory:
        work = Path(directory)
        work.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="selftest-", dir=work) as tmp:
        folder = Path(tmp)
        if work is not None:
            expect(folder.resolve().parent == work.resolve(), f"the work folder {folder} is inside {work}")
        t0 = 10 * sec
        fx = FakeProbe(folder, 100, "effect", 1, t0, "2026-12-10T14:00:00.000")
        ins = FakeProbe(folder, 100, "instrument", 1, t0, "2026-12-10T14:00:00.000")
        for p in (fx, ins):
            p.emit("ptab", t0, 999, 0, i=9, id="slot005", name="Slot 005", vst=123456789, steps=0)
            p.emit("thread", t0, 999, 0, of=main, name="", prio=0, found=1)
            p.emit("thread", t0, 999, 0, of=audio_a, name="FL audio", prio=15, found=1)
            p.emit("windows", t0, 999, 0, list=[{"h": 1, "of": main, "cls": "TFruityLoopsMainForm",
                                                  "title": "probe_master.flp - FL Studio 2026"}])
            p.emit("construct", t0 + 1000, main, 1, inst=1, kind=p.kind)
            p.emit("getState", t0 + 2000, main, 1, size=548, play=0)
            p.emit("setState", t0 + 3000, main, 1, size=548, ok=1, ver=1, play=0)
            p.emit("nonrt", t0 + 4000, main, 1, v=0, prev=0, seq=1, pb=0)
            p.emit("prepare", t0 + 5000, main, 1, sr=rate, max=1024, lat=0, tail=0, off=0, **{"in": 2, "out": 2})
            p.emit("getTail", t0 + 6000, main, 1, sec="inf")
        fx.emit("track", t0 + 7000, main, 1, name="Master", argb=4278190080)
        # M28: the message thread's own windows, titles read with GetWindowText and InternalGetWindowText
        fx.emit("msgWindows", t0 + 7500, main, 1, list=[
            {"h": 1, "cls": "TFruityLoopsMainForm", "get": "probe_master.flp - FL Studio 2026",
             "internal": "probe_master.flp - FL Studio 2026", "same": 1},
            {"h": 7, "cls": "TPluginForm", "get": "Answered", "internal": "Stored", "same": 0}])
        fx.emit("presLatency", t0 + 8000, main, 1, dir=1, bus=0, smp=512)
        ins.emit("latency", t0 + 9000, main, 1, smp=1024, choice=2, sr=rate, why="param")
        ins.emit("release", t0 + 9000 + 50_000_000, main, 1)
        ins.emit("prepare", t0 + 9000 + 60_000_000, main, 1, sr=rate, max=1024, lat=1024, tail=0, off=0,
                 **{"in": 0, "out": 2})

        # One second stopped, then four passes of a one-bar song loop, in FL-like blocks.
        t = t0 + sec
        sample = {"fx": 0, "ins": 0}

        def block(p, key, n, ppq, playing, tid, extra=None, when=None, msg=0):
            fields = {"smp": sample[key], "n": n, "in": 2, "out": 2, "lat": 0, "bpm": bpm, "ppq": ppq,
                      "bar": math.floor(ppq / 4) * 4, "tsn": 4, "tsd": 4, "hs": 0, "ip": 0.0, "op": 0.1}
            if playing:
                fields["play"] = 1
            if extra:
                fields.update(extra)
            p.emit("block", when if when is not None else t, tid, msg, **fields)
            sample[key] += n

        sizes = [214, 213, 214, 1, 213, 512]
        k = 0
        while t < t0 + 2 * sec:                 # stopped: valid tempo, PPQ parked at 0
            for p, key in ((fx, "fx"), (ins, "ins")):
                block(p, key, 512, 0.0, False, audio_a)
            t += int(512 / rate * sec)
        # FL's timeline runs on through a wrap: a block that crosses the loop end either ends exactly
        # on it (the next block reports the loop start), or runs on past it (the next block reports
        # the loop start plus the overshoot).
        ppq = 0.0
        passes, overshoots = 4, [0.0, 100.0, 37.0]

        def notes_and_clicks(n, tid, pass_index):
            for beat in range(8):                # this pass's beats, and the next pass's in an overshoot
                if ppq <= beat < ppq + n * per and (beat < 4 or pass_index < passes - 1):
                    offset = int(math.ceil((beat - ppq) / per - 1e-9))
                    if offset < n:
                        ins.emit("midi", t, tid, 0, bs=sample["ins"], o=offset, b=[0x90, 60 + beat % 4, 100])
            # an upstream latency of 66 samples: the Master probe hears the click of beat 1 late
            target = 1.0 + 66 * per
            if pass_index > 0 and ppq <= target < ppq + n * per:
                offset = int(math.ceil((target - ppq) / per - 1e-9))
                fx.emit("click", t, tid, 0, smp=sample["fx"] + offset, bs=sample["fx"], o=offset, ppq=ppq,
                        bpm=bpm, play=1, pk=0.5, pre=0.0, post=0.0)

        for pass_index in range(passes):
            while True:
                n = sizes[k % len(sizes)]
                k += 1
                tid = audio_a if k % 2 else audio_b
                extra = {"cyc": 1}
                if pass_index > 0:
                    extra["loop"] = [0.0, 4.0]   # FL sends loop points only after the first pass
                crossing = ppq + n * per >= 4.0 - 1e-12
                if crossing and pass_index == passes - 1:
                    break
                if crossing:
                    over = overshoots[pass_index]
                    n = max(1, int(round((4.0 - ppq) / per)) + int(over))
                notes_and_clicks(n, tid, pass_index)
                for p, key in ((fx, "fx"), (ins, "ins")):
                    block(p, key, n, ppq, True, tid, extra)
                t += int(n / rate * sec)
                if crossing:
                    ppq = 0.0 if overshoots[pass_index] == 0.0 else ppq + n * per - 4.0
                    break
                ppq += n * per
        # autosave every five seconds during playback, on a worker thread
        for i in range(3):
            fx.emit("getState", t0 + 2 * sec + i * 5 * sec, saver, 0, size=548, play=1)
        # stop: setProcessing(false)
        stop_t = t
        for p, key in ((fx, "fx"), (ins, "ins")):
            block(p, key, 512, ppq, False, audio_a)
            p.emit("reset", stop_t + 1_000_000, audio_a, 0)
        t += int(512 / rate * sec)
        # automation of slot005 and a pitch bend
        for i in range(10):
            ins.emit("param", t + i * 1000, audio_a, 0, i=9, id="slot005", v=i / 10, text=f"{i / 10:.4f}")
        ins.emit("param", t, main, 1, i=4, id="tag", v=0.125, text="A", st=1)
        ins.emit("midi", t, audio_a, 0, bs=sample["ins"], o=0, b=[0xE0, 0, 72])
        # a tempo ramp 140 -> 150 with PPQ quantised to 96-PPQ ticks
        tempo, ppq_q = 140.0, 8.0
        t += sec
        for i in range(200):
            n = 214
            for p, key in ((fx, "fx"), (ins, "ins")):
                block(p, key, n, round(ppq_q * 96) / 96, True, audio_a, {"bpm": tempo})
            ppq_q += n * tempo / 60.0 / rate
            tempo = min(150.0, tempo + 0.05)
            t += int(n / rate * sec)
        # an export on FL's main thread, 20x faster than real time, with the offline flag
        t += sec
        fx.emit("nonrt", t, main, 1, v=1, prev=0, seq=2, pb=0)
        fx.emit("prepare", t + 1000, main, 1, sr=rate, max=512, lat=0, tail=0, off=1, **{"in": 2, "out": 2})
        sample["fx"] = 0
        render_start = t + 2000
        for i in range(400):
            block(fx, "fx", 512, i * 512 * per, True, main, {"off": 1},
                  when=render_start + int(i * 512 / rate / 20 * sec), msg=1)
        t = render_start + int(400 * 512 / rate / 20 * sec) + sec
        fx.emit("nonrt", t, main, 1, v=0, prev=1, seq=3, pb=0)
        fx.emit("lost", t, 999, 0, n=3, total=3)
        fx.emit("filesDropped", t, main, 1, items=["C:\\x\\a.wav"], x=10, y=10)
        fx.close(t + 1)
        ins.close(t + 1)
        # a second part of the instrument's log (rotation) is merged with the first
        part2 = FakeProbe(folder, 100, "instrument", 1, t + 2, "2026-12-10T14:00:59.000", part=2)
        part2.emit("getState", t + 3, main, 1, size=548, play=0)
        part2.close(t + 4)
        (folder / "garbage.jsonl").write_text("not json\n", encoding="utf-8")

        session = load([folder])
        kinds = sorted(i.kind for i in session.instances if i.stem != "garbage")
        expect(kinds == ["effect", "instrument"], f"two instances, got {kinds}")
        fx_i = next(i for i in session.instances if i.kind == "effect")
        in_i = next(i for i in session.instances if i.kind == "instrument" and i.stem.endswith("-1"))
        expect(len(in_i.files) == 2, "the rotated part is merged")
        expect(len(in_i.by_type["getState"]) == 2, "both parts' getState lines are read")
        expect(session.main_threads[100] == {main}, "FL's main window thread found")

        tr = transport(in_i)
        expect(len(tr["starts"]) == 2, f"two transport starts, got {len(tr['starts'])}")
        expect(len(tr["stops"]) == 1, f"one stop, got {len(tr['stops'])}")
        wraps = [j for j in tr["jumps"] if j["jump"] < 0]
        expect(len(wraps) == 3, f"three wraps, got {len(wraps)}")
        expect(all(j["length"] == 4.0 for j in wraps), f"loop length 4 beats: {[j['length'] for j in wraps]}")
        expect(wraps[0]["kind"].startswith("wrap, block split") and abs(wraps[0]["overshoot"]) < 0.01,
               f"first wrap split at the loop start: {wraps[0]['kind']} {wraps[0]['overshoot']}")
        expect(wraps[1]["kind"] == "wrap inside a block" and abs(wraps[1]["overshoot"] - 100.0) <= 0.5,
               f"second wrap 100 samples past the start: {wraps[1]['kind']} {wraps[1]['overshoot']}")
        expect(abs(wraps[2]["overshoot"] - 37.0) <= 0.5, f"third wrap 37 samples past: {wraps[2]['overshoot']}")
        expect(not any(b.get("loop") for b in tr["playing"] if b["t"] < wraps[0]["block"]["t"]),
               "no loop points before the first wrap")

        clicks = click_offsets(fx_i)
        expect(len(clicks) == 3, f"three clicks found, got {len(clicks)}")
        expect(all(abs(c["beat"] - 66.0) <= 1.0 for c in clicks), f"clicks 66 samples late: {[c['beat'] for c in clicks]}")

        placement = note_placement(in_i)
        expect(placement["count"] >= 12, f"note-ons found: {placement['count']}")
        gaps = [g for gaps in placement["intervals"].values() for g in gaps]
        expect(gaps and all(g in (82285, 82286) for g in gaps), f"notes repeat a bar apart: {gaps[:8]}")

        segments = render_segments(fx_i)
        offline = [s for s in segments if s["offline"] > 0.99]
        expect(len(offline) == 1, f"one offline render, got {len(offline)}")
        if offline:
            s = offline[0]
            expect(s["count"] == 400 and s["sizes"][0] == (512, 400), "400 blocks of 512")
            expect(15 < s["factor"] < 25, f"about 20x real time, got {s['factor']:.1f}")
            expect(s["message"] == 1.0 and set(s["threads"]) == {main}, "rendered on the main thread")

        m15 = transport(fx_i)
        ramp = [b for b in fx_i.blocks if b.get("bpm", 140.0) > 140.0]
        expect(len(ramp) > 100, "the tempo ramp is read")
        expect(len(m15["tempo_steps"]) >= 150, f"tempo steps counted: {len(m15['tempo_steps'])}")
        expect(any(abs(r) > 0.01 for r in m15["residuals"]), "tick-quantised PPQ shows as residuals")

        states = fx_i.by_type["getState"]
        intervals = [(b["t"] - a["t"]) / 1e9 for a, b in zip(states, states[1:])]
        expect(sum(1 for i in intervals if abs(i - 5.0) < 1e-6) == 2, f"autosave every 5 s: {intervals}")

        p = parameter_changes(in_i)
        expect(len(p["changes"].get(9, [])) == 10 and p["restored"] == 1, "slot005 driven 10 times, 1 restore")
        expect(p["ptab"][9]["vst"] == 123456789, "the VST3 ParamID comes from the ptab line")
        m = midi_summary(in_i)
        expect(m["kinds"]["pitch bend"] == 1 and m["bends"][0][1] == 72 * 128 - 8192, "pitch bend decoded")
        expect(fx_i.tag() == "-" and in_i.tag() == "A", "tags follow the parameter")
        expect(len(process_gaps(fx_i)) >= 1, "the pause between the ramp and the render is a gap")
        expect(any(e["e"] == "release" for e in near(in_i, in_i.by_type["latency"][0]["t"], 0, 3)),
               "FL's release after a latency change is found")

        text = summary(session)
        for heading in ("## M1 ", "## M2 ", "## M3, M20", "## M4 ", "## M5 ", "## M6 ", "## M7 ", "## M11 ",
                        "## M12 ", "## M15 ", "## M16 ", "## M17 ", "## M25 ", "## M26 ", "## M28 "):
            expect(heading in text, f"the summary has a section {heading.strip()}")
        expect("[FL main window]" in text, "the summary names FL's main thread")
        expect("Master" in text, "the summary shows the track name")
        expect("| 100 | 1000 [FL main window] | TPluginForm | Answered | Stored | NO | 1 |" in text,
               "M28 shows a window whose two titles differ")
        expect("- pid 100: FL's main window, read on the message thread: GetWindowText and InternalGetWindowText "
               "both give 'probe_master.flp - FL Studio 2026'." in text, "M28 answers for FL's main window")

        problems = check([folder], ["effect", "instrument"], ["prepare", "block"])
        expect(any("lost" in p for p in problems), "check reports lost events")
        expect(any("malformed" in p for p in problems), "check reports the malformed file")

        # --since and --until keep the lines logged once or on change (msgWindows among them), so M28
        # still answers for a log opened before the --since time; this one opened at 14:00:00.
        trimmed = summary(load([folder], since="14:00:01"))
        expect("| 100 | 1000 [FL main window] | TPluginForm | Answered | Stored | NO | 1 |" in trimmed,
               "M28's table keeps a msgWindows line logged before --since")
        expect("- pid 100: FL's main window, read on the message thread: GetWindowText and InternalGetWindowText "
               "both give 'probe_master.flp - FL Studio 2026'." in trimmed,
               "M28 answers from a msgWindows line logged before --since")

        # M28's answer in six other processes: the titles agree, they differ, FL's main window
        # belongs to another thread than the message thread (whose list holds other windows, or none
        # at all), there is no FL main window at all, or the snapshots put FL's main window on the
        # message thread but its logged list lacks it (more than 24 windows, or not visible then).
        m28 = folder / "m28"
        m28.mkdir()
        plugin_window = [{"cls": "TPluginForm", "get": "Spool Probe Effect (dev)",
                          "internal": "Spool Probe Effect (dev)", "same": 1}]
        for pid, owner, listed in (
                (300, 1, [{"cls": "TFruityLoopsMainForm", "get": "a.flp - FL Studio 2026",
                           "internal": "a.flp - FL Studio 2026", "same": 1}]),
                (301, 1, [{"cls": "TFruityLoopsMainForm", "get": "b.flp - FL Studio 2026",
                           "internal": "FL Studio 2026", "same": 0}]),
                (302, 5, plugin_window),
                (303, None, plugin_window),
                (304, 5, []),
                (305, 1, plugin_window)):
            probe = FakeProbe(m28, pid, "effect", 1, t0, "2026-12-10T14:00:00.000")
            if owner is not None:
                probe.emit("windows", t0, 999, 0, list=[{"h": 1, "of": owner, "cls": "TFruityLoopsMainForm",
                                                          "title": "x.flp - FL Studio 2026"}])
            probe.emit("msgWindows", t0 + 1, 1, 1, list=listed)
            probe.close(t0 + 2)
        answers = main_window_titles(load([m28]))
        expect(any(a.startswith("- pid 300:") and "both give 'a.flp - FL Studio 2026'" in a for a in answers),
               f"M28: the titles agree in pid 300: {answers}")
        expect(any(a.startswith("- pid 301:") and "GetWindowText gives 'b.flp - FL Studio 2026', "
                   "InternalGetWindowText 'FL Studio 2026'" in a for a in answers),
               f"M28: the titles differ in pid 301: {answers}")
        expect(any(a.startswith("- pid 302:") and "belongs to thread [5], not to the message thread [1]" in a
                   for a in answers), f"M28: FL's main window is on another thread in pid 302: {answers}")
        expect(any(a.startswith("- pid 303:") and "no FL main window" in a for a in answers),
               f"M28: no FL main window in pid 303: {answers}")
        expect(any(a.startswith("- pid 304:") and "belongs to thread [5], not to the message thread [1]" in a
                   for a in answers), f"M28: FL's main window is on another thread in pid 304, whose message "
                                      f"thread lists no window: {answers}")
        expect([a for a in answers if a.startswith("- pid 305:")] == [
                   "- pid 305: FL's main window belongs to the message thread [1], but it is not in that thread's "
                   "logged window lists (more than 24 windows, or not visible then)."],
               f"M28: FL's main window is on the message thread but not in its list in pid 305: {answers}")

        # Logs read while the probes still write them: a last line still being written is left
        # out, not counted as malformed; a file that cannot be read is reported, not a crash.
        live = folder / "live"
        live.mkdir()
        probe = FakeProbe(live, 400, "effect", 1, t0, "2026-12-10T14:00:00.000")
        probe.emit("prepare", t0 + 1, main, 1, sr=rate, max=512, lat=0, tail=0, off=0, **{"in": 2, "out": 2})
        probe.handle.write('{"t": 10000000002, "e": "blo')
        probe.handle.close()
        (live / "20261210-140000-p401-effect-1.jsonl").mkdir()   # opening a folder fails like a locked file
        session = load([live])
        written = next((i for i in session.instances if i.pid == 400), None)
        expect(written is not None and written.malformed == 0 and len(written.events) == 2,
               "a log still being written is read up to its last whole line")
        expect(list(session.unopened) == ["20261210-140000-p401-effect-1.jsonl"],
               f"a log that cannot be opened is reported: {session.unopened}")
        expect("could not be read" in summary(session), "the summary names the log it could not read")
        expect(any("could not be read" in problem for problem in check([live], ["effect"], ["prepare"])),
               "check reports the log it could not read")

        # WAV: clicks on a 140 BPM grid after 0.5 s of silence, read back in every format
        clip = make_clicks(140.0, 2, 48000)
        silent = [0.0] * 48000
        wav = folder / "export.wav"
        write_wav(wav, 48000, 2, silent + clip)
        info = analyse_wav(wav, bpm=140.0)
        expect(info["first_sound"] == 24000, f"head silence of 24000 frames, got {info['first_sound']}")
        expect(len(info["clicks"]) == 8, f"eight clicks, got {len(info['clicks'])}")
        expect(info["grid"] and max(abs(d) for d in info["grid"]["deviations"]) <= 0.5 + 1e-9,
               "clicks on the grid within half a sample")
        expect(info["clicks"] and info["clicks"][0]["at"] == 24000, "first click at the end of the silence")
        expect(info["last_sound"] is not None and info["last_sound"] >= 24000 + len(clip) // 2 - 3,
               f"the last sound is at the end of the clip: {info['last_sound']}")
        for bits in (16, 24):
            pcm = folder / f"pcm{bits}.wav"
            scale = 32767 if bits == 16 else 8388607
            frames = [int(round(v * scale)) for v in clip[:2000]]
            if bits == 16:
                body = array.array("h", frames).tobytes()
            else:
                body = b"".join(v.to_bytes(3, "little", signed=True) for v in frames)
            header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + len(body), b"WAVE", b"fmt ", 16, 1, 2, 48000,
                                 48000 * 2 * bits // 8, 2 * bits // 8, bits, b"data", len(body))
            pcm.write_bytes(header + body)
            r, c, s = read_wav(pcm)
            expect(r == 48000 and c == 2 and abs(s[0] - clip[0]) < 2.0 / scale and abs(s[1] - clip[1]) < 2.0 / scale,
                   f"{bits}-bit PCM read back")

        # Splices: passes that are whole-sample copies match exactly at the rounded jump; passes
        # of a continuous signal show the fractional period.
        loop = 0.25 * bar                       # 20571.43 samples, one beat
        source = [0.3 * math.sin(2 * math.pi * 997.0 * i / rate) + 0.2 * math.sin(2 * math.pi * 3001.0 * i / rate)
                  for i in range(int(loop) + 2)]
        copies, starts = [], []
        for pass_index in range(3):
            starts.append(float(len(copies)))
            copies += source[:int(round((pass_index + 1) * loop)) - int(round(pass_index * loop))]
        result = splice_analysis(copies, starts, rate, windows=4)
        expect(all(r["residual_db"] < -120 for r in result), f"whole-sample passes match: {result}")

        def shape(tau):
            return (0.3 * math.sin(2 * math.pi * 997.0 * tau / rate)
                    + 0.2 * math.sin(2 * math.pi * 3001.0 * tau / rate + 1.0)
                    + 0.1 * math.sin(2 * math.pi * 7919.0 * tau / rate + 2.0))

        continuous = [shape(math.fmod(i, loop)) for i in range(int(3 * loop))]
        starts = [0.0, loop, 2 * loop]
        result = splice_analysis(continuous, starts, rate, windows=4)
        expect(all(abs(r["estimate"] - loop) < 0.15 for r in result),
               f"the sub-sample estimate finds the fractional loop: {[round(r['estimate'], 3) for r in result]}")
        expect(all(-60 < r["residual_db"] < -3 for r in result),
               f"a fractional loop leaves a residual at the best whole jump: {[r['residual_db'] for r in result]}")

    if failures:
        print("probe-report selftest: FAILED")
        for f in failures:
            print("  - " + f)
        return 1
    print("probe-report selftest: all checks passed")
    return 0


# =================================================================================================

def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command")

    p = sub.add_parser("summary", help="the measurement tables")
    p.add_argument("paths", nargs="*")
    p.add_argument("--since")
    p.add_argument("--until")
    p.add_argument("--out")

    p = sub.add_parser("wav", help="clicks, head silence and length of a WAV")
    p.add_argument("files", nargs="+")
    p.add_argument("--bpm", type=float)
    p.add_argument("--threshold", type=float, default=CLICK_THRESHOLD)

    p = sub.add_parser("splice", help="residual between consecutive loop passes of a capture")
    p.add_argument("capture")
    p.add_argument("--log")
    p.add_argument("--capture-id", type=int)
    p.add_argument("--loop-samples", type=float)
    p.add_argument("--first", type=float, default=0.0)
    p.add_argument("--passes", type=int, default=8)
    p.add_argument("--window-ms", type=float, default=50.0)
    p.add_argument("--search", type=int, default=2,
                   help="whole samples searched each side of the measured period (DESIGN 6.6.4 tunes "
                        "within +/-2; widen it if the correlation stays low)")

    p = sub.add_parser("make-clicks", help="the looping test clip")
    p.add_argument("out")
    p.add_argument("--bpm", type=float, required=True)
    p.add_argument("--bars", type=int, default=4)
    p.add_argument("--rate", type=int, default=48000)

    p = sub.add_parser("check", help="assertions on logs (ctest)")
    p.add_argument("paths", nargs="+")
    p.add_argument("--kinds", default="instrument,effect")
    p.add_argument("--events", default="construct,prepare,block")

    p = sub.add_parser("selftest", help="this tool's own test")
    p.add_argument("--dir", help="where its temporary folder goes (default: the system's temporary folder)")

    args = parser.parse_args(argv)
    command = args.command or "summary"

    if command == "summary":
        session = load(getattr(args, "paths", None) or [default_log_dir()], getattr(args, "since", None),
                       getattr(args, "until", None))
        text = summary(session)
        if getattr(args, "out", None):
            Path(args.out).write_text(text, encoding="utf-8")
            print(f"wrote {args.out}")
        else:
            sys.stdout.write(text)
        return 0

    if command == "wav":
        for f in args.files:
            sys.stdout.write(wav_report(f, analyse_wav(f, args.bpm, args.threshold)))
        return 0

    if command == "splice":
        rate, channels, samples = read_wav(args.capture)
        x = channel(samples, channels)
        if args.log:
            starts, _ = pass_starts_from_log(args.log, args.capture_id)
        elif args.loop_samples:
            starts = [args.first + k * args.loop_samples for k in range(args.passes)]
            starts = [s for s in starts if s + args.loop_samples <= len(x)]
        else:
            parser.error("splice needs --log or --loop-samples")
        rows = [[k + 1, fmt(r["start"], 2), fmt(r["period"], 3), r["best"], fmt(r["c"], 6), fmt(r["residual_db"], 1),
                 fmt(r["estimate"], 3), fmt(r["fixed"][1], 1)]
                for k, r in enumerate(splice_analysis(x, starts, rate, args.window_ms, search=args.search))]
        sys.stdout.write("\n".join(table(["pass", "start (frame)", "period (frames)", "best whole jump",
                                          "correlation", "residual (dB)", "sub-sample estimate",
                                          "residual at the rounded period (dB)"], rows)) + "\n")
        return 0

    if command == "make-clicks":
        write_wav(args.out, args.rate, 2, make_clicks(args.bpm, args.bars, args.rate))
        print(f"wrote {args.out}: {args.bars} bars at {args.bpm} BPM, {args.rate} Hz, float32 stereo")
        return 0

    if command == "check":
        problems = check(args.paths, [k for k in args.kinds.split(",") if k],
                         [e for e in args.events.split(",") if e])
        if problems:
            print("probe-report check: FAILED")
            for p in problems:
                print("  - " + p)
            return 1
        session = load(args.paths)
        print(f"probe-report check: {len(session.instances)} logs, "
              f"{sum(len(i.events) for i in session.instances)} lines, all checks passed")
        return 0

    if command == "selftest":
        return selftest(args.dir)

    parser.print_help()
    return 2


if __name__ == "__main__":
    sys.exit(main())
