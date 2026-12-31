"""What the steps have in common: photographs of the registry, thumbnails and times of Explorer, and their comparison."""

import collections
import gzip
import json
import re
import statistics

OURS = "{BC2ADA92-E683-4E61-A4C1-84D25B4B6587}"
# Everything that LibreCodec writes has one of these in its name or in its value.
OUR_CLASSES = (
    "BC2ADA92-E683-4E61-A4C1-84D25B4B6587",
    "8865A1CD-102F-44DF-BB87-EB1FCB1BD362",
    "5108C288-9CE2-443C-A2A3-A792325D36C1",
)
LOOK = ". C:\\Check\\look.ps1\n"


def must(result):
    code, output = result
    if code != 0:
        raise RuntimeError(f"exit code {code}\n{output[-3000:]}")
    return output


def snapshot(machine, stage):
    """The registry as an administrator sees it, and what comes of it for the user, in programs with 64 and 32 bits."""
    must(machine.run("admin", LOOK + f"""
$file = 'C:\\Check\\registry.gz'
$count = [Look]::Dump($file, $registryPlaces)
Send-Result $file '{stage}/registry.gz'
"$count entries"
""", 900))
    for bits in (64, 32):
        must(machine.run("user", LOOK + f"""
$file = 'C:\\Check\\user\\associations-{bits}.json'
$text = ConvertTo-Json @(Get-Associations) -Compress
[IO.File]::WriteAllText($file, $text, (New-Object Text.UTF8Encoding $false))
Send-Result $file '{stage}/associations-{bits}.json'
""", 900, bits))


def read_registry(results, stage):
    entries = {}
    with gzip.open(results / stage / "registry.gz", "rt", encoding="utf-8") as lines:
        for line in lines:
            parts = line.rstrip("\n").split("\t")
            path, name, kind, value = (parts + ["", "", ""])[:4]
            entries[(path, name)] = (kind, value)
    return entries


# What Windows, its Store and Explorer change by themselves while somebody works.
RESTLESS = re.compile(
    r"\\Local Settings\\|\\ActivatableClasses\\|\\AppX[0-9a-z]{20,}|\\Extensions\\ContractId|PackageRepository|"
    r"\\Explorer\\FileExts\\[^\\]+\\OpenWithList|\\TaskCache\\Tree\\Microsoft|ApplicationAssociationToasts|"
    r"\\VirtualStore|\\MrtCache|\\MuiCache|\\Shell\\Bag|\\BagMRU", re.IGNORECASE)


def compare_registry(results, before, after):
    """Returns the differences as text, first those that name LibreCodec, and how many Windows has made itself."""
    old = read_registry(results, before)
    new = read_registry(results, after)
    lines = []
    restless = 0
    for key in sorted(old.keys() | new.keys(), key=lambda pair: (pair[0].lower(), pair[1].lower())):
        if old.get(key) == new.get(key):
            continue
        path, name = key
        if RESTLESS.search(path):
            restless += 1
            continue
        sign = "+" if key not in old else "-" if key not in new else "~"
        was = old.get(key, ("", ""))[1]
        now = new.get(key, ("", ""))[1]
        lines.append(f"{sign} {path}  [{name}]  {was}" + (f"  =>  {now}" if sign == "~" else "") if sign != "+"
                     else f"+ {path}  [{name}]  {now}")
    return lines, restless


def read_associations(results, stage, bits=64):
    text = (results / stage / f"associations-{bits}.json").read_text("utf-8-sig")
    return {entry["Extension"].lower(): entry for entry in json.loads(text)}


def compare_associations(results, before, after, bits=64):
    """What is different for the user: a list of (extension, what, before, after)."""
    old = read_associations(results, before, bits)
    new = read_associations(results, after, bits)
    empty = collections.defaultdict(str)
    changes = []
    for extension in sorted(old.keys() | new.keys()):
        for what in ("Kind", "Program", "Name", "App", "Thumbnails", "OldThumbnails"):
            was = old.get(extension, empty)[what] or ""
            now = new.get(extension, empty)[what] or ""
            if was != now:
                changes.append((extension, what, was, now))
    return changes


def percentile(values, share):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(len(ordered) * share))] if ordered else 0


def summary(values):
    if not values:
        return "none"
    return (f"{len(values)} values, median {statistics.median(values):.0f}, p95 {percentile(values, 0.95):.0f}, "
            f"max {max(values):.0f} ms")
