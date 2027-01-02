"""Check the time boundaries of the original grouped Store launches. Never score a different set of starts."""

import json
import statistics


def validate(rows, files, table):
    if len(rows) != 3 * len(files):
        raise ValueError("missing or extra launches")
    for position, row in enumerate(rows):
        index, attempt = divmod(position, 3)
        file = files[index]
        if (row["File"], row["Trial"]) != (file, attempt + 1):
            raise ValueError("changed file order or repetition")
        total = row["Total"]
        if type(total) is not int or total != table["store " + file][attempt]:
            raise ValueError("trace does not match the original player result")
        call, returned, meter, end = (row[k] for k in ("CallAt", "ReturnAt", "MeterAt", "EndAt"))
        if total == -2:
            # Failure to prepare a shell item is possible even before the call.
            if not (row["HResult"] < 0 and -1 <= call <= returned <= end and returned >= 0 and meter == -1):
                raise ValueError("inconsistent refusal")
            continue
        if row["HResult"] < 0 or not 0 <= call <= returned <= meter <= end:
            raise ValueError("inconsistent activation or meter time")
        if total == -1:
            if end < 15000:
                raise ValueError("early timeout")
        elif not (meter <= total <= end + 1 and total >= 0 and row["Polls"] > row["MeterErrors"] >= 0):
            # Phase stamps are truncated to ms; the unchanged player total rounds to nearest.
            raise ValueError("inconsistent signal time")


def record(run, label, files, table, output):
    try:
        rows = [json.loads(line[6:]) for line in output.splitlines() if line.startswith("TRACE ")]
        (run.results / f"startup-{label}.json").write_text(json.dumps(rows, indent=1), encoding="utf-8")
        validate(rows, files, table)
    except (ValueError, TypeError, KeyError, IndexError) as problem:
        # Mark incomplete instrumentation as a failure, but still run the original sound checks.
        run.check(False, f"{label}: invalid activation trace: {problem}")
        return
    run.check(True, f"{label}: {len(rows)} Store phase records match the original starts in order")
    observations = [row["Witness"] for row in rows]
    errors = {str(w["Error"]) for w in observations if w["Error"]}
    run.check(not errors and all(w["Rate"] > 0 for w in observations), f"{label}: observer opened: {sorted(errors)}")
    mp3 = [row["Witness"] for row in rows if row["File"] == "tone.mp3"]
    run.check(any(w["MeterMs"] >= 0 and w["ToneSpanMs"] >= 5 for w in mp3),
              f"{label}: parallel meter and 440 Hz calibration on at least one MP3")
    if label.endswith("-load"):
        print("Starts fully inside the workload:", sum(w["LoadCovered"] for w in observations), "of", len(rows))
    else:
        run.check(all(w["Workers"] == 0 for w in observations), f"{label}: no added workload")
    for row in rows:
        w = row["Witness"]
        print(label, row["File"], row["Trial"], "original", row["Total"], "return", row["ReturnAt"],
              "meter ready", row["MeterAt"], "parallel", round(w["MeterMs"], 1), "tone", round(w["ToneMs"], 1),
              "span", round(w["ToneSpanMs"], 1), "ms")
    print("Medians on audible trials only (ms): setup, ActivateForFile, after return, count. Not the timing gate.")
    for file in files:
        heard = [row for row in rows if row["File"] == file and row["Total"] > 0]
        if heard:
            print(file, statistics.median(r["CallAt"] for r in heard),
                  statistics.median(r["ReturnAt"] - r["CallAt"] for r in heard),
                  statistics.median(r["Total"] - r["ReturnAt"] for r in heard), len(heard))
