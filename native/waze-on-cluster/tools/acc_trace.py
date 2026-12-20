#!/usr/bin/env python3
"""Inspect the dedicated ACC trace saved by waze-on-cluster.

The tool reads either a Save logs .tar.gz archive or the raw JSONL files.  It
never extracts an archive.  A labels CSV can associate time windows with the
ACC speed selected by the driver, allowing candidate encodings to be ranked.
"""

import argparse
import csv
import io
import json
import math
import statistics
import sys
import tarfile
from collections import Counter, defaultdict

TRACE = "run-waze-on-cluster-acc.jsonl"
SOURCES = ("guidance", "mode", "xad", "longitudinal", "desired1", "desired2", "speed")


def _lines(path):
    if tarfile.is_tarfile(path):
        with tarfile.open(path, "r:*") as archive:
            members = [m for m in archive.getmembers() if m.isfile()]
            for suffix in (TRACE + ".1", TRACE):
                for member in members:
                    if member.name.endswith("/" + suffix) or member.name == suffix:
                        stream = archive.extractfile(member)
                        if stream:
                            yield from io.TextIOWrapper(stream, encoding="utf-8", errors="replace")
    else:
        with open(path, encoding="utf-8", errors="replace") as stream:
            yield from stream


def read_records(paths):
    records, bad = [], 0
    for path in paths:
        for line in _lines(path):
            try:
                row = json.loads(line)
                if not isinstance(row, dict):
                    raise ValueError("record is not an object")
                records.append(row)
            except ValueError:
                bad += 1
    return records, bad


def _numeric(value, prefix="raw"):
    if isinstance(value, bool) or value is None:
        return
    if isinstance(value, (int, float)) and math.isfinite(value):
        yield prefix, float(value)
    elif isinstance(value, dict):
        for key, child in value.items():
            yield from _numeric(child, prefix + "." + str(key))
    elif isinstance(value, list):
        for pos, child in enumerate(value):
            yield from _numeric(child, prefix + "[" + str(pos) + "]")


def samples(records):
    return [r for r in records if not r.get("event") and r.get("source") in SOURCES and "raw" in r and isinstance(r.get("t"), (int, float))]


def gaps(records):
    missing, backwards = 0, 0
    last = {}
    for row in records:
        if not isinstance(row.get("seq"), int):
            continue
        key = row.get("session", "")
        before = last.get(key)
        if before is not None:
            if row["seq"] > before + 1:
                missing += row["seq"] - before - 1
            elif row["seq"] <= before:
                backwards += 1
        last[key] = row["seq"]
    return missing, backwards


def summary(records, bad, out=sys.stdout):
    data = samples(records)
    missing, backwards = gaps(records)
    print("ACC trace", file=out)
    print("  records: %d (%d samples, %d events, %d malformed lines)" %
          (len(records), len(data), len(records) - len(data), bad), file=out)
    if records:
        times = [r["t"] for r in records if isinstance(r.get("t"), (int, float))]
        if times:
            print("  interval: %d .. %d ms" % (min(times), max(times)), file=out)
    print("  sessions: %d; missing sequence numbers: %d; backwards/repeated: %d" %
          (len({r.get("session", "") for r in records}), missing, backwards), file=out)
    counts = Counter(r.get("source", "unknown") for r in data)
    print("  sources: " + ", ".join("%s=%d" % (s, counts[s]) for s in SOURCES if counts[s]), file=out)
    events = Counter(str(r.get("source")) + "." + str(r["event"]) for r in records if r.get("event"))
    if events:
        print("  events: " + ", ".join("%s=%d" % item for item in sorted(events.items())), file=out)
    values = defaultdict(set)
    for row in data:
        if row["source"] == "speed":
            continue
        for name, value in _numeric(row.get("raw")):
            values[row.get("source") + "." + name].add(value)
    print("  numeric candidates:", file=out)
    for name in sorted(values):
        vals = sorted(values[name])
        shown = vals[:8]
        text = ", ".join(_number(v) for v in shown)
        if len(vals) > len(shown):
            text += ", ..."
        print("    %s (%d): %s" % (name, len(vals), text), file=out)


def _number(value):
    if float(value).is_integer():
        n = int(value)
        return "%d (0x%x)" % (n, n) if n >= 0 else str(n)
    return "%g" % value


def speed_correlations(records):
    """Rank raw fields that merely track the sampled vehicle speed."""
    pairs = defaultdict(list)
    ages = defaultdict(list)
    for row in samples(records):
        if row["source"] == "speed":
            continue
        speed = row.get("speed")
        if isinstance(speed, bool) or not isinstance(speed, (int, float)):
            continue
        for path, value in _numeric(row.get("raw")):
            name = row["source"] + "." + path
            pairs[name].append((value, float(speed)))
            if isinstance(row.get("age"), (int, float)):
                ages[name].append(float(row["age"]))
    answer = []
    for name, values in pairs.items():
        if len(values) < 3:
            continue
        xs, ys = zip(*values)
        xbar, ybar = statistics.mean(xs), statistics.mean(ys)
        xx = sum((x - xbar) ** 2 for x in xs)
        yy = sum((y - ybar) ** 2 for y in ys)
        if xx == 0 or yy == 0:
            continue
        corr = sum((x - xbar) * (y - ybar) for x, y in values) / math.sqrt(xx * yy)
        age = statistics.median(ages[name]) if ages[name] else None
        answer.append((abs(corr), corr, name, len(values), age))
    return sorted(answer, reverse=True)


def write_csv(records, path):
    columns = ["t", "mono", "session", "seq", "source", "speed", "age", "event", "raw", "hex"]
    with open(path, "w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, columns)
        writer.writeheader()
        for row in records:
            writer.writerow({key: json.dumps(row.get(key), ensure_ascii=False, separators=(",", ":"))
                             if key in ("raw", "hex") else row.get(key, "") for key in columns})


def read_labels(path):
    with open(path, encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    labels = []
    for row in rows:
        labels.append((float(row["start_ms"]), float(row["end_ms"]), float(row["set_kmh"])))
    if any(end < start for start, end, _ in labels):
        raise ValueError("labels contain end_ms before start_ms")
    return labels


def _candidate_windows(records, labels, lag_ms=0):
    found = defaultdict(lambda: defaultdict(list))
    for row in samples(records):
        if row["source"] == "speed":
            continue
        when = row["t"] + lag_ms
        for pos, (start, end, _) in enumerate(labels):
            if start <= when <= end:
                for path, value in _numeric(row.get("raw")):
                    found[row["source"] + "." + path][pos].append(value)
    return found


def rank(records, labels):
    """Return compact bitfield/scale/lag hypotheses ordered by RMSE."""
    ranked = []
    masks = (0xfff, 0x3ff, 0x1ff, 0xff, 0x7f, 0x3f)
    scales = (0.01, 1/64, 1/32, 1/16, 0.1, 0.25, 0.5, 1.0, 2.0, 3.6, 4.0)
    for lag_ms in (-2000, -1000, -500, 0, 500, 1000, 2000):
        for name, windows in _candidate_windows(records, labels, lag_ms).items():
            pairs = [(values, labels[pos][2]) for pos, values in windows.items() if values]
            if len(pairs) < 2 or len({target for _, target in pairs}) < 2:
                continue
            integral = all(float(value).is_integer() and value >= 0 for values, _ in pairs for value in values)
            encodings = [("value", lambda x: x)]
            if integral:
                for shift in range(13):
                    for mask in masks:
                        encodings.append(("(value >> %d) & 0x%x" % (shift, mask),
                                          lambda x, s=shift, m=mask: (int(x) >> s) & m))
            for expression, decode in encodings:
                # A counter in the high bits can change the median of the
                # packed word. Decode each sample before pooling a window.
                decoded = [statistics.median(decode(v) for v in values) for values, _ in pairs]
                if len(set(decoded)) < 2:
                    continue
                for scale in scales:
                    offset = statistics.mean(target - value * scale for value, (_, target) in zip(decoded, pairs))
                    errors = [value * scale + offset - target for value, (_, target) in zip(decoded, pairs)]
                    rmse = math.sqrt(statistics.mean(error * error for error in errors))
                    ranked.append((rmse, name, expression, scale, offset, len(pairs), lag_ms))
    return sorted(ranked, key=lambda item: (item[0], -item[5], abs(item[6]), item[1]))


def print_ranked(records, labels, out=sys.stdout, limit=12):
    ranked = rank(records, labels)
    print("Labeled ACC candidates (%d windows):" % len(labels), file=out)
    if not ranked:
        print("  insufficient samples; at least two different set_kmh labels are required", file=out)
        return
    shown = set()
    for rmse, name, expression, scale, offset, count, lag_ms in ranked:
        if name in shown:
            continue
        shown.add(name)
        print("  RMSE %.3f km/h  n=%d lag=%+d ms  %s: (%s) * %g %+g" %
              (rmse, count, lag_ms, name, expression, scale, offset), file=out)
        if len(shown) >= limit:
            break
    correlations = speed_correlations(records)
    if correlations:
        print("  raw fields most correlated with actual vehicle speed (possible false candidates):", file=out)
        for _, corr, name, count, age in correlations[:5]:
            lag = "unknown age" if age is None else "median sample age %.0f ms" % age
            print("    r=%+.3f n=%d %s; %s" % (corr, count, name, lag), file=out)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Analyze the dedicated ACC trace without extracting Save logs archives.")
    parser.add_argument("trace", nargs="+", help="woc-logs-*.tar.gz or acc.jsonl files")
    parser.add_argument("--csv", metavar="FILE", help="write every record as a timeline CSV")
    parser.add_argument("--labels", metavar="FILE", help="CSV columns start_ms,end_ms,set_kmh for deliberate ACC settings")
    parser.add_argument("--top", type=int, default=12, help="number of labeled hypotheses to show (default: 12)")
    args = parser.parse_args(argv)
    records, bad = read_records(args.trace)
    summary(records, bad)
    if args.csv:
        write_csv(records, args.csv)
    if args.labels:
        print_ranked(records, read_labels(args.labels), limit=max(1, args.top))
    return 0 if records else 2


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, tarfile.TarError, ValueError) as error:
        print("acc_trace: %s" % error, file=sys.stderr)
        raise SystemExit(2)
