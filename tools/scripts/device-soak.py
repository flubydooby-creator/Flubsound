#!/usr/bin/env python3
"""Real-device soak matrix of the desktop app (docs/11 E53, R1.5).

Runs `Flubsound Pro --device-soak` (app/Source/shell/DeviceSoak.h) once per
row, one after the other (rows share the device, so they never overlap),
and prints one table of what each found: callback timing (late and
over-budget callbacks, the longest callback against its period), output
underruns (measured on shared-mode WASAPI, docs/13 S12) and xruns, device
restarts and errors, the discontinuity detector's findings on the
device-bound output by class, and memory growth. Every row writes its own
JSON report and summary into --out.

    python tools/scripts/device-soak.py --app "build/app/FlubsoundPro_artefacts/Release/Flubsound Pro.exe" \
        --device "Digital Audio (S/PDIF) (High Definition Audio Device)" --minutes 10 --out soak-reports
    python tools/scripts/device-soak.py --app ... --device ... --rows default --minutes 30 --out soak-reports

The rows (--rows picks them by name, comma separated; default: the first three):
  low-default   "Windows Audio (Low Latency Mode)", the device's default buffer, Balanced
  low-min       the same at the smallest buffer the device offers
  shared        "Windows Audio" (shared mode) at its default buffer, Balanced
  default       the app's first-run configuration (as low-default), for long runs
  capture       the capture soak (docs/13 S12, app/Source/shell/CaptureSoak.h): a
                program without a window plays music on --capture-source (default:
                the same output), Flubsound captures it, and the captured frames are
                compared with that music one by one

--silent hands the device zeros only: the engine runs and is checked as
always, and nothing can be heard (docs/13 S12). A capture row is always
silent on --device; its source is heard on --capture-source.

--full-buffers runs every row with "Keep the delay short" off (docs/11 E42e:
the output as full as JUCE keeps it), to compare; --capture-endpoint lets the
capture row read the source's own output too.

Use an output nothing is connected to (or nobody listens to): the soak
plays generated music and a game scene at -6 dB with automation, which
reaches full scale (the 7.1 fold over 0 dBFS, strip gain up to +6 dB,
protection cycled through Off). The app refuses the system default output
(exit 3, nothing opened; it has no --allow-audible here) and an output the
device type does not list. The output is pinned: the app only ever asks for
that output, and a device JUCE opens by itself instead (its fallback when the
pinned one fails) plays silence and is closed, which ends the row (exit 4).
The app is a windowed program, so its output is only kept when redirected,
as this script does (each row's .log).

Exit code 0 when every row ran clean, 1 when a row had findings, 2 when a
row could not run (bad arguments, device missing, aborted).
Standard library only.
"""
import argparse
import json
import os
import subprocess
import sys
import time

ROWS = {
    "low-default": ["--type", "Windows Audio (Low Latency Mode)", "--profile", "balanced"],
    "low-min": ["--type", "Windows Audio (Low Latency Mode)", "--buffer", "min", "--profile", "balanced"],
    "shared": ["--type", "Windows Audio", "--profile", "balanced"],
    "default": ["--type", "Windows Audio (Low Latency Mode)", "--profile", "balanced"],
    "capture": ["--type", "Windows Audio (Low Latency Mode)", "--profile", "balanced"], # + --capture-source (main)
}


def run_row(app, device, name, extra, minutes, seed, out_dir, interval):
    report = os.path.join(out_dir, f"{name}.json")
    cmd = [app, "--device-soak", "--device", device, "--minutes", str(minutes), "--seed", str(seed),
           "--report", report] + extra
    if interval:
        cmd += ["--interval", str(interval)]
    started = time.time()
    with open(os.path.join(out_dir, f"{name}.log"), "w", encoding="utf-8") as log:
        code = subprocess.call(cmd, stdout=log, stderr=subprocess.STDOUT)
    data = None
    if os.path.exists(report):
        with open(report, encoding="utf-8") as f:
            data = json.load(f)
    return code, data, time.time() - started


def delay_text(data):
    d = data.get("delay")
    if d is None:
        return ""
    o = d["output"]
    held = (f", {o['spareBlocks']}/{o['fullBlocks']} blocks, {o['growths']} growths, latest {o['latestReadyMs']:.1f} ms"
            if o["paced"] else "")
    return f"  delay {d['readoutMs']:.1f} ms (output {o['waitMs']:.1f}{held})"


def row_line(name, code, data):
    if data is None:
        return f"{name:12s} exit {code}: no report (see {name}.log)"
    if "flubsoundCaptureSoak" in data:
        c, w, f, d, dev = data["comparison"], data["capture"], data["fifo"], data["discontinuities"], data["device"]
        found = sum(d[s][k] for s in ("afterFifo", "engineOutput") for k in ("click", "dropout", "non-finite", "dc-step"))
        return (f"{name:12s} exit {code} {data['verdict']:8s} {dev['bufferSize']:5d} smp {data['seconds']:7.1f} s  "
                f"compared {c['matchedFrames']} frames: {c['breaks']} breaks ({c['lostFrames']} lost, {c['extraFrames']} extra, "
                f"{c['alteredFrames']} altered)  gaps {w['gaps']} restarts {w['restarts']}  FIFO underruns {f['underruns']} overflows {f['overflows']} "
                f"level {f['lowestMs']:.1f}-{f['highestMs']:.1f} ms of {f['targetMs']:.1f}, drift {f['correctionMeanPpm']:+.0f} ppm  "
                f"detections {found}  output underruns {dev['underruns']} late {dev['late']}"
                + ("  (one shared clock)" if data["sharedClock"] else "") + delay_text(data)
                + (f"  heard from {'the output itself' if data['lanes']['onEndpoint'] else 'the per-app capture'}" if "lanes" in data else ""))
    t = data["timing"]
    d = data["discontinuities"]
    lost = t.get("outputUnderruns", {"measured": False})
    underruns = f"{lost['count']} ({lost['lostMs']:.1f} ms)" if lost["measured"] else "not measured"
    dev = data["device"]
    m = data["memory"]
    classes = d["perClass"]
    return (f"{name:12s} exit {code} {data['verdict']:8s} {dev['bufferSize']:5d} smp {data['secondsAnalysed']:7.1f} s  "
            f"late {t['late']:3d} over {t['overBudget']:3d} max {t['durationMaxMs']:6.2f} ms ({100 * t['maxLoad']:5.1f} %)  "
            f"underruns {underruns}  xruns {t['xrunsDevice']:3d}  restarts {dev['restarts']} errors {dev['errors']}  "
            f"clicks {d['click']} dropouts {d['dropout']} nan {d['non-finite']} dc {d['dc-step']} "
            f"[trans {classes['transition']} static {classes['static']} prog {classes['programme']} restart {classes['restart']} "
            f"gap {classes.get('gap', 0)} headroom {classes.get('headroom', 0)}]  "
            f"mem {m.get('privateGrowthAfterFirstMinuteMB', 0):+.2f} MB" + delay_text(data))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--app", required=True, help="the Flubsound Pro executable")
    ap.add_argument("--device", required=True, help="the output, exactly as the device type lists it")
    ap.add_argument("--minutes", type=float, default=10.0)
    ap.add_argument("--rows", default="low-default,low-min,shared")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--interval", type=float, default=0.0, help="mean ms between actions (default: the app's 2000)")
    ap.add_argument("--silent", action="store_true", help="hand the device zeros only (--silent-device)")
    ap.add_argument("--full-buffers", action="store_true", help="without the short delay (docs/11 E42e)")
    ap.add_argument("--capture-endpoint", action="store_true", help="the capture row may read the source's output itself")
    ap.add_argument("--capture-source", default="", help="the capture row's source plays here (default: --device)")
    ap.add_argument("--out", default="device-soak-reports")
    args = ap.parse_args()

    names = [r.strip() for r in args.rows.split(",") if r.strip()]
    unknown = [n for n in names if n not in ROWS]
    if unknown:
        print(f"unknown rows: {', '.join(unknown)} (known: {', '.join(ROWS)})", file=sys.stderr)
        return 2
    os.makedirs(args.out, exist_ok=True)

    worst = 0
    lines = []
    for i, name in enumerate(names):
        print(f"[{time.strftime('%H:%M:%S')}] {name}: {args.minutes} min ...", flush=True)
        extra = list(ROWS[name])
        if name == "capture":
            extra += ["--capture-source", args.capture_source or args.device]
            if args.capture_endpoint:
                extra.append("--capture-endpoint")
        elif args.silent:
            extra.append("--silent-device")
        if args.full_buffers:
            extra.append("--full-buffers")
        code, data, wall = run_row(args.app, args.device, name, extra, args.minutes, args.seed + i, args.out, args.interval)
        line = row_line(name, code, data)
        print(f"  {line}  (wall {wall:.0f} s)", flush=True)
        lines.append(line)
        worst = max(worst, 2 if code >= 2 else code)

    print("\nsummary")
    for line in lines:
        print("  " + line)
    return worst


if __name__ == "__main__":
    sys.exit(main())
