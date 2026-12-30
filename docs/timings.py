#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Print per-step wall spans and their overlap, in milliseconds.

A step's span includes its main-thread intervals and its children, including
speculative/discarded children. Repeated step names are grouped (so retries can
introduce gaps). Overlap is the union of intersections with other steps' spans,
not a sum of process CPU time. Nested phases are deliberately excluded.
"""
import json
import sys


def timeline(events):
    spans = {}
    for event in events:
        if event["kind"] == "step":
            name = event["name"]
        elif event["kind"] == "process":
            name = event["step"]
        else:
            continue
        start, end = event["start"], event["end"]
        previous = spans.get(name, (start, end))
        spans[name] = min(start, previous[0]), max(end, previous[1])
    print(f'{"step":32} {"start":>11} {"end":>11} {"duration":>11} {"overlap":>11}')
    for name, (start, end) in sorted(spans.items(), key=lambda row: row[1][0]):
        intervals = sorted(
            (max(start, a), min(end, b))
            for other, (a, b) in spans.items()
            if other != name and a < end and start < b
        )
        overlap, covered = 0.0, start
        for a, b in intervals:
            overlap += max(0.0, b - max(a, covered))
            covered = max(covered, b)
        print(f'{name:32} {start:11.3f} {end:11.3f} {end-start:11.3f} {overlap:11.3f}')


if __name__ == "__main__":
    with open(sys.argv[1], encoding="utf-8") as source:
        timeline(json.loads(line) for line in source if line.strip())
