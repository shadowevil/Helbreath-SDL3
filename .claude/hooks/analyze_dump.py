"""Analyse candidates.jsonl from replay_dump.py: hits, cost saved, follow-ups, extra turns, thresholds.

    python analyze_dump.py candidates.jsonl [--sample 25] [--seed 1] [--cap 100] [--cat 300] [--sed 200]

Cost model, in token-turns (the unit the setup cost is also quoted in):
  saved = the dump's tokens (chars/4) carried through every later turn of that run, capped at --cap turns.
          cat: all of it, less the narrow reads that replace it (25%) when the agent did not read that file again anyway.
          sed: only the lines above the limit (the agent re-issues the same read cut to the limit).
  paid  = SETUP tokens per extra turn. A denied call is a turn. cat: deny + grep -n (+2; the narrow read replaces the
          dump), or +1 when the agent read the file in parts anyway. sed: +1 (re-issued shorter).
  "learned": the agent has met the block earlier in the same run and goes straight to the narrow form (cat 0/1, sed 0).
"""
import argparse
import json
import random
import statistics
import sys
from collections import Counter

SETUP = 60000
NARROW_FRACTION = 0.25


def kind_of(c):
    if c["struct"][0][0] == "sed":
        return "sed"
    return "ps" if c["tool"] == "PowerShell" else "cat"


def fire_measure(c, ct, st):
    """The largest firing segment's lines on the disk as it is now, else 0."""
    return max([n for k, n in c["disk"] if n > (st if k == "sed" else ct)] or [0])


def persisted(c):
    return c["head"].startswith("<persisted-output>")


def is_hit(c, ct, st):
    """What the live hook decides, corrected for files that changed since: a segment over its threshold on the disk as
    it is now counts only if what came back then held at least that many lines (or the output was too large to inline).
    A file gone now is judged, for a single-segment command, by the length of what it returned then."""
    if c["err"]:
        return False
    m = fire_measure(c, ct, st)
    if m:
        return persisted(c) or c["lines"] >= 0.9 * m
    if len(c["struct"]) > len(c["disk"]) and c.get("nsegs", 1) == 1:
        return c["lines"] > (st if c["struct"][0][0] == "sed" else ct)
    return False


def drift_rejected(c, ct, st):
    m = fire_measure(c, ct, st)
    return bool(m) and not c["err"] and not persisted(c) and c["lines"] < 0.9 * m


def followed(c):
    return bool(c["follow_narrow"] or c["follow_full"])


def first_in_run(rows):
    """Ids of the first hit of each transcript: the one an agent cannot have learned from."""
    seen = set()
    first = set()
    for c in rows:
        if c["file"] not in seen:
            seen.add(c["file"])
            first.add(c["id"])
    return first


def extra_turns(c, learned):
    if kind_of(c) == "sed":
        return 0 if learned else 1
    if learned:
        return 0 if followed(c) else 1
    return 1 if followed(c) else 2


def saved_token_turns(c, cap, sed_limit):
    carried = min(c["after"], cap)
    if kind_of(c) == "sed":
        span = max([n for k, n in c["disk"] if k == "sed"] or [c["lines"]])
        return c["chars"] / 4.0 * carried * max(0, span - sed_limit) / max(span, 1)
    return c["chars"] / 4.0 * carried * (1.0 if followed(c) else 1 - NARROW_FRACTION)


def net(c, cap, learned, sed_limit=200):
    return saved_token_turns(c, cap, sed_limit) - SETUP * extra_turns(c, learned)


def sweep_line(label, h, cap, sed_limit):
    f = first_in_run(h)
    return "  %-9s %5d hits %6.2f Mch  turns %5d/%-5d  net %7.1f / %7.1f" % (
        label, len(h), sum(c["chars"] for c in h) / 1e6, sum(extra_turns(c, False) for c in h),
        sum(extra_turns(c, c["id"] not in f) for c in h), sum(net(c, cap, False, sed_limit) for c in h) / 1e6,
        sum(net(c, cap, c["id"] not in f, sed_limit) for c in h) / 1e6)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("path")
    ap.add_argument("--sample", type=int, default=25)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--cap", type=int, default=100)
    ap.add_argument("--cat", type=int, default=300)
    ap.add_argument("--sed", type=int, default=200)
    a = ap.parse_args()
    rows = [json.loads(l) for l in open(a.path, encoding="ascii") if l.strip()]
    hit = [c for c in rows if is_hit(c, a.cat, a.sed)]
    print("disk says fire but the result then was shorter (file changed since): %d rejected; persisted (too large to inline) among hits: %d"
          % (sum(1 for c in rows if drift_rejected(c, a.cat, a.sed)), sum(1 for c in hit if persisted(c))))
    print("candidates %d, hits at cat>%d sed>%d: %d (%d single-segment commands, %d mixed)"
          % (len(rows), a.cat, a.sed, len(hit), sum(1 for c in hit if c.get("nsegs", 1) == 1), sum(1 for c in hit if c.get("nsegs", 1) != 1)))
    print("by kind: %s" % dict(Counter(kind_of(c) for c in hit)))
    print("by agent: main %d, subagent %d" % (sum(1 for c in hit if c["kind"] == "main"), sum(1 for c in hit if c["kind"] != "main")))
    ag = Counter()
    agc = Counter()
    for c in hit:
        t = c["kind"].split("/")[0]
        ag[t] += 1
        agc[t] += c["chars"]
    for t, n in ag.most_common():
        print("  agent type %-16s %4d hits %9d chars" % (t, n, agc[t]))
    chars = sorted(c["chars"] for c in hit)
    print("result chars returned to the agent: total %d, median %d, p90 %d; lines returned median %d"
          % (sum(chars), statistics.median(chars), chars[int(len(chars) * 0.9)], statistics.median(c["lines"] for c in hit)))
    nof = [c for c in hit if not followed(c)]
    print("follow-up within 15 calls, same file: none %d (edited it next %d), narrow read/grep %d, another full dump/read %d"
          % (len(nof), sum(1 for c in nof if c["follow_edit"]), sum(1 for c in hit if c["follow_narrow"]), sum(1 for c in hit if c["follow_full"])))
    afters = [min(c["after"], a.cap) for c in hit]
    print("tool calls left in the run after a hit: median %d, mean %.0f (cap %d)" % (statistics.median(afters), statistics.mean(afters), a.cap))
    first = first_in_run(hit)
    print("runs with at least one hit: %d" % len(first))
    for kind in ("cat", "ps", "sed", "all"):
        h = [c for c in hit if kind == "all" or kind_of(c) == kind]
        if not h:
            continue

        def lr(c):
            return c["id"] not in first
        print("%-4s %4d hits: extra turns %d (no learning) .. %d (learns after the first block); saved %.1f M token-turns, "
              "setup paid %.1f .. %.1f M; net %.1f .. %.1f M; hits that lose %d .. %d" % (
                  kind, len(h), sum(extra_turns(c, False) for c in h), sum(extra_turns(c, lr(c)) for c in h),
                  sum(saved_token_turns(c, a.cap, a.sed) for c in h) / 1e6,
                  sum(extra_turns(c, False) for c in h) * SETUP / 1e6, sum(extra_turns(c, lr(c)) for c in h) * SETUP / 1e6,
                  sum(net(c, a.cap, False, a.sed) for c in h) / 1e6, sum(net(c, a.cap, lr(c), a.sed) for c in h) / 1e6,
                  sum(1 for c in h if net(c, a.cap, False, a.sed) < 0), sum(1 for c in h if net(c, a.cap, lr(c), a.sed) < 0)))
    print("\ncat/ps threshold sweep (sed fixed at %d): hits, Mchars, extra turns no-learn/learn, net M no-learn / learn" % a.sed)
    for ct in (100, 150, 200, 250, 300, 400, 500, 800):
        print(sweep_line("cat>%d" % ct, [c for c in rows if is_hit(c, ct, a.sed) and kind_of(c) != "sed"], a.cap, a.sed))
    print("\nsed threshold sweep (the span a block asks the agent to cut to):")
    for st in (100, 150, 200, 250, 300, 400, 500):
        print(sweep_line("sed>%d" % st, [c for c in rows if is_hit(c, a.cat, st) and kind_of(c) == "sed"], a.cap, st))
    print("\ncat/ps result-size bands (no learning):")
    for lo_c, hi_c in ((0, 3000), (3000, 8000), (8000, 12000), (12000, 20000), (20000, 10 ** 9)):
        band = [c for c in hit if kind_of(c) != "sed" and lo_c <= c["chars"] < hi_c]
        if band:
            print("  %6d-%-9d %4d hits  net %7.1f M  followed %d" % (lo_c, hi_c, len(band), sum(net(c, a.cap, False, a.sed) for c in band) / 1e6,
                                                                    sum(1 for c in band if followed(c))))
    if a.sample:
        print("\nsample of %d hits (seed %d):" % (a.sample, a.seed))
        pool = list(hit)
        random.Random(a.seed).shuffle(pool)
        for i, c in enumerate(pool[:a.sample], 1):
            det = ["%s=%d" % (k, n) for k, n in c["disk"]][:6]
            cmd = " ".join(c["cmd"].split())[:110].encode("ascii", "replace").decode("ascii")
            print("%2d. [%s] %s fires@%d ln, returned %d ln %d ch%s segs=%s fn=%d ff=%d fe=%d\n      cmd: %s\n      disk measures: %s\n      head: %s" % (
                i, c["kind"][:14], c["ts"][:10], fire_measure(c, a.cat, a.sed) or c["lines"], c["lines"], c["chars"],
                " PERSISTED" if persisted(c) else "", c.get("nsegs"), c["follow_narrow"], c["follow_full"], c["follow_edit"], cmd,
                " | ".join(det)[:150].encode("ascii", "replace").decode("ascii"),
                " ".join(c["head"].split())[:70].encode("ascii", "replace").decode("ascii")))


if __name__ == "__main__":
    sys.exit(main())
