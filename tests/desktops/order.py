"""Windows 11 upgrade only: observe seven files at all seven positions. The existing gate is unchanged."""

from collections import Counter
import json
import statistics

from checks import must


FILES = ("tone.mp3", "tone.wav", "tone.dts", "around.opus", "film.mp4", "hevc.mkv", "remux.m2ts")


def orders():
    # Step by three so successive rounds do not always start with neighbouring files.
    for i in range(len(FILES)):
        start = (3 * i) % len(FILES)
        yield FILES[start:] + FILES[:start]


def validate(rows):
    plan = list(orders())
    if len(rows) != len(FILES) ** 2:
        raise ValueError("Missing launches")
    for ordinal, row in enumerate(rows):
        turn, position = divmod(ordinal, len(FILES))
        if (row["Round"], row["Position"], row["File"]) != (turn + 1, position + 1, plan[turn][position]):
            raise ValueError("Changed order")
        if row["Total"] >= 0 and not 0 <= row["Activation"] <= row["Total"]:
            raise ValueError("Inconsistent timer")
    for index in range(len(FILES)):
        if Counter(row["File"] for row in rows if row["Position"] == index + 1) != Counter(FILES):
            raise ValueError("Unbalanced positions")


def interleaved(run):
    # Keep the same stop interval, Store app, volume threshold, activation and timeout as Measure-Start.
    sequence = ",".join(name for turn in orders() for name in turn)
    report = must(run.machine.run("user", r"""
. C:\Check\sound.ps1
Stop-Players
$trial = 0
$sequence = 'SEQUENCE' -split ','
$rows = foreach ($name in $sequence) {
    $file = "C:\Check\sounds\$name"
    $appProcess = [uint32]0
    $utc = [DateTime]::UtcNow.ToString('o')
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $result = [App]::Open($storePlayer, $file, [ref]$appProcess)
    $activation = $watch.ElapsedMilliseconds
    $total = if ($result -lt 0) { -2 } else { [int][Sound]::Wait($watch, 15000) }
    [pscustomobject]@{
        File = $name
        Round = 1 + [int][math]::Floor($trial / 7)
        Position = 1 + ($trial % 7)
        StartedUtc = $utc
        Activation = $activation
        Total = $total
        Result = '0x{0:X8}' -f $result
    }
    $trial++
    Stop-Players
}
$rows | ConvertTo-Json -Compress
""".replace("SEQUENCE", sequence), 1200))
    rows = json.loads(report)
    (run.results / "order.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
    validate(rows)
    run.check(True, "each file has occupied each position once; times are measured on the same clock")
    baseline = statistics.median(run.state["without"]["store tone.mp3"])
    run.check(baseline > 0, "positive original MP3 control")
    limit = baseline + 900
    run.check(all(row["Total"] > 0 for row in rows), "all 49 launches returned a signal")
    for file in FILES:
        launches = [row for row in rows if row["File"] == file]
        totals = [row["Total"] for row in launches]
        median = statistics.median(totals)
        print(file, totals, "activation", [row["Activation"] for row in launches])
        run.check(0 < median < limit, f"{file}: median of seven {median} ms < {limit} ms")
