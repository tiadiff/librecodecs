"""Report #8 separately from the shell and thumbnail tests. Only consume results from this run."""

import json
import os
from pathlib import Path
import re
import statistics
import sys

FILES = (("tone.mp3", "MP3"), ("film.mp4", "H.264 + AAC / MP4"),
         ("hevc.mkv", "HEVC + DTS / MKV"), ("remux.m2ts", "H.264 + AC-3 / M2TS"))


def samples(data, key):
    values = data.get(key, [])
    if not isinstance(values, list) or len(values) != 3 or not all(type(x) is int for x in values):
        raise ValueError(f"missing launch times for {key}")
    return statistics.median(values)


def result(clean, current):
    # Same budget as in the guest trial. Silence and refused activations are not fast launches.
    return 0 < clean and 0 < current < clean + 900


def display(value):
    if value is None:
        return "—"
    return str(value) if value > 0 else "no sound" if value == -1 else "not opened"


def check(root, sha, build):
    rows = []
    archive = None
    failed = False
    for machine in ("win10-a", "win10-b", "win11-a", "win11-b"):
        folder = root / ("desktop-" + machine)

        def read(name):
            return json.loads((folder / (name + ".json")).read_text("utf-8-sig"))

        report = read("checks")
        digest = report.get("sha256", "")
        if (report.get("revision") != sha or str(report.get("build")) != build or
                not re.fullmatch("[0-9a-f]{64}", digest) or archive and archive != digest):
            raise ValueError("inconsistent candidate on " + machine)
        archive = digest
        stages = {stage["name"]: stage for stage in report["steps"]}
        upgrade = machine.endswith("-a")
        required = ["system", "before", "package", "old_version" if upgrade else "new_version"]
        if upgrade:
            required.append("update")
        if any(not stages[stage]["passed"] for stage in required):
            raise ValueError("unverified installation on " + machine)
        before = read("players-without")
        old = read("players-old") if upgrade else None
        after = read("players-with")
        base = samples(before, "store tone.mp3")
        for filename, label in FILES:
            key = "store " + filename
            original = samples(before, key)
            previous = samples(old, key) if old else None
            candidate = samples(after, key)
            passed = result(base, candidate)
            if not passed:
                failed = True
            columns = [machine, label, display(original), display(previous), display(candidate), "OK" if passed else "FAIL"]
            rows.append("| " + " | ".join(columns) + " |")
    summary = ["## First sound in the Windows Store player (#8)", "", f"Commit `{sha}`. ZIP SHA-256 `{archive}`.", "",
               "Time from opening the file to sound at the virtual endpoint. Median of 3 launches, in ms. "
               "A upgrades from the public 0.15.0; B installs the candidate directly. "
               "The short transport-stream sample is remuxed without re-encoding. These are not physical-PC benchmarks.", "",
               "| Machine | File | No LibreCodec | 0.15.0 | Candidate | Check |", "|---|---|---:|---:|---:|---|", *rows, "",
               "Check: audible start less than 900 ms above that machine's native MP3 median. "
               "This job checks the startup regression only, not Explorer, file associations or other apps."]
    return not failed, "\n".join(summary) + "\n"


if __name__ == "__main__":
    ok, text = check(Path(sys.argv[1]), os.environ["REVISION"], os.environ["CANDIDATE"])
    print(text)
    if "GITHUB_STEP_SUMMARY" in os.environ:
        with Path(os.environ["GITHUB_STEP_SUMMARY"]).open("a", encoding="utf-8") as output:
            output.write(text)
    sys.exit(0 if ok else 1)
