"""What the steps have in common: photographs of the registry, thumbnails and times of Explorer, and their comparison."""

import collections
import gzip
import json
import re
import statistics

OURS = "{BC2ADA92-E683-4E61-A4C1-84D25B4B6587}"
# Classes registered for playback, thumbnails, properties, pictures and the scheduled user setup.
OUR_CLASSES = (
    "29D35099-5A65-49F6-9738-E77AF7BE962F",
    "750FE6E8-4890-4938-A174-C70D6592B669",
    "5327220B-9EAD-47D9-B6F0-39DB17A4DBE1",
    "C1E0161C-8C69-4457-9E08-E3B5732333FE",
    "A8FA16FE-6F4D-42D6-A8B7-5187007A5065",
    "518FB1A3-770D-403A-9A2D-7530330C73C7",
    "4B001C78-B0FF-4B00-B5B3-4E3BF564E48D",
    "0878399D-E9CF-4EEE-8962-E02AC240A2EE",
    "BC2ADA92-E683-4E61-A4C1-84D25B4B6587",
    "FA5E3311-6A34-45C9-8744-598FE4EB9715",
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


def changed_file_types(lines):
    """Additions to free slots are allowed, replacing or losing a prior entry is not."""
    protected = re.compile(r"\\KindMap  \[\.|\\\.[^\\ ]+  \[(Content Type|PerceivedType)\]", re.I)
    return [line for line in lines if line.startswith(("-", "~")) and protected.search(line)]


def file_type_records(results, stage):
    """Only the evidence needed to tell a returned label from a lost one."""
    return {key: value for key, value in read_registry(results, stage).items()
            if key[0].startswith((r"HKLM\SOFTWARE\Classes\.", r"HKLM\SOFTWARE\LibreCodecs")) and
            (key[1] in ("PerceivedType", "Content Type", "(default)") or key[1].startswith("."))}


def returned_own_label(line, clean, installed, before, after):
    """An editor installed after LibreCodec may take the name but leave our old image label behind.
    Check the original state and the receipts, not a list of exceptions by file extension.
    """
    match = re.fullmatch(r"- (HKLM\\SOFTWARE\\Classes\\(\.[^\\ ]+))  \[PerceivedType\]  (image|video|audio)", line)
    if not match:
        return False
    path, extension, label = match.groups()
    kind = path, "PerceivedType"
    claim = r"HKLM\SOFTWARE\LibreCodecs\FileTypes", extension
    content = path, "Content Type"
    mime_claim = r"HKLM\SOFTWARE\LibreCodecs\ContentTypes", extension
    owner = path, "(default)"
    return (kind not in clean and claim not in clean and
            all(table.get(kind) == table.get(claim) == ("String", label) for table in (installed, before)) and
            kind not in after and claim not in after and mime_claim not in after and
            content in installed and installed[content] == installed.get(mime_claim) == before.get(mime_claim) and
            all(before.get(field) and before[field][0] == "String" and before[field][1] and
                before[field] != installed.get(field) and before[field] == after.get(field) for field in (content, owner)))


def lost_file_types(results, lines, before, after, over_our_offer):
    changes = changed_file_types(lines)
    if not over_our_offer or not changes:
        return changes
    snapshots = [file_type_records(results, stage) for stage in ("0-before", "2-new", before, after)]
    return [line for line in changes if not returned_own_label(line, *snapshots)]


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

VIEWER = "LibreCodecs.Picture"
# Windows' photo thumbnails and the providers that only read an optional, embedded picture. LibreCodec may take
# their place until the next removal. Other thumbnail providers and the programs for opening files must stay.
PHOTO = "{C7657C4A-9F68-40FA-A4DF-96BC08EB3551}"
EMBEDDED = {
    "{9DBD2C50-62AD-11D0-B806-00C04FD706EC}",  # compound documents of Windows
    "{E64164EB-1AE0-4C50-BAEF-A413C2B3A4BC}",  # 3MF
    "{355822FC-86F1-4BE8-B5F0-A33736789641}",  # Word
    "{72B66649-3DBF-429F-BD6F-7774A9784B78}",  # Excel
    "{35C5242B-7455-4F9C-962B-369EA43ED6F3}",  # PowerPoint
    "{AFE9E2F0-5BBA-4169-A33B-EE3727AC3482}",  # Visio
    "{506F4668-F13E-4AA1-BB04-B43203AB3CC0}",  # Visio Viewer
}


def is_ours(line):
    upper = line.upper()
    return "LIBRECODECS" in upper or any(clsid in upper for clsid in OUR_CLASSES)


def wrong_programs(results, before, after, bits=64, installed_after=None, clean=None):
    """A double click must still open the same program. An editor that only offers to edit is not a player.
    UserChoice is checked separately, also for Clipchamp. Ignore changes to translated names alone.
    """
    old = read_associations(results, before, bits)
    new = read_associations(results, after, bits)
    baseline = read_associations(results, installed_after, bits) if installed_after else {}
    initial = read_associations(results, clean, bits) if clean else {}
    for extension, earlier in old.items():
        later = new.get(extension, {})
        previous = earlier.get("App") or earlier.get("Program") or ""
        if installed_after:
            original = baseline.get(extension, {})
            if previous == (original.get("App") or original.get("Program") or ""):
                # If the clean snapshot is available, do not exempt genuine, pre-existing programs. A default that
                # LibreCodec just offered for a free name (e.g. .dif) may yield to a spreadsheet program later.
                prior = initial.get(extension, {})
                if not clean or (not (prior.get("App") or prior.get("Program")) and
                                 previous.startswith(("Microsoft.ZuneMusic_", "Microsoft.ZuneVideo_"))):
                    continue
        current = later.get("App") or later.get("Program") or ""
        if not previous or earlier.get("Kind") == VIEWER or previous.casefold() == current.casefold():
            continue
        if previous.startswith("Clipchamp.Clipchamp_") and (not current or current.startswith("Microsoft.Zune")):
            continue
        yield f"{extension} opened by {previous}, now {current or 'nobody'}"


def wrong_thumbnails(results, before, after, bits=64, installed_after=None, clean=None):
    """An older provider hidden by a new one counts too. Compare removal with the actual clean snapshot."""
    initial = read_associations(results, clean, bits) if clean else {}
    baseline = read_associations(results, installed_after, bits) if installed_after else {}
    old = read_associations(results, before, bits)
    new = read_associations(results, after, bits)
    for extension, earlier in old.items():
        later = new.get(extension, {})
        was = (earlier.get("Thumbnails") or "").upper()
        now = (later.get("Thumbnails") or "").upper()
        old_style = (earlier.get("OldThumbnails") or "").upper()
        kept_older = (later.get("OldThumbnails") or "").upper()
        if (old_style and old_style not in EMBEDDED | {PHOTO, OURS, "{3F30C968-480A-4C6C-862D-EFC0897BB84B}"}
                and old_style != kept_older):
            yield f"{extension} lost its older thumbnail provider {old_style}"
            continue
        if was == now:
            continue
        if was == PHOTO and not now and extension in initial and extension in baseline:
            # For names such as .apng we supply the Windows photo provider temporarily. Only excuse returning to a
            # previously empty slot, never the disappearance of a provider that Windows or another program supplied.
            prior = initial[extension]
            offered = (baseline[extension].get("Thumbnails") or "").upper()
            if (offered == PHOTO and not prior.get("Thumbnails") and not prior.get("OldThumbnails")
                    and old_style == kept_older):
                # An older provider may have arrived meanwhile. It is then the one that must stay.
                continue
        if now == OURS and (was or old_style) in EMBEDDED | {PHOTO, "{3F30C968-480A-4C6C-862D-EFC0897BB84B}"}:
            continue
        if was == OURS or not was and (not old_style or now != OURS):
            continue
        yield f"{extension} thumbnails by {was or old_style}, now {now or 'nobody'}"


def raw_refusals(store, baseline, failures):
    """Only the two synthetic fixtures, with the very same refusal on a clean Windows with Microsoft's decoder."""
    return {name for name in ("picture.crw", "picture.nef")
            if store and baseline.get(name) == failures.get(name) == "0x80070490"}


def file_explorer_registration(results, stage, extension, entry):
    # Windows 10's File Explorer registers a private extension named after the package, not Microsoft.*.
    # The displayed name is localized. Match the association to its own class in the user registry instead.
    package = "c5e2524a-ea46-4f67-841f-6a9465d9d515"
    app = package + "_cw5n1h2txyewy!App"
    if extension != "." + package or entry.get("App") != app:
        return False
    if any(entry.get(field) for field in ("Program", "Thumbnails", "OldThumbnails")):
        return False
    path = "HKCU\\Software\\Classes\\" + entry["Kind"] + "\\Application\t"
    details = {}
    with gzip.open(results / stage / "registry.gz", "rt", encoding="utf-8") as records:
        for line in records:
            if line.startswith(path):
                parts = line.rstrip("\n").split("\t")
                if len(parts) == 4 and parts[2] == "String":
                    details[parts[1]] = parts[3]
    return details.get("AppUserModelID") == app and details.get("ApplicationCompany") == "Microsoft Corporation"


def newly_registered_apps(results, before, after, bits, changes):
    """Windows provisions its inbox apps during the first minutes of a new desktop, e.g. Outlook for .eml.

    Report those additions separately. Require an entirely empty previous association AND the creation of the
    corresponding AppX class in the registry between snapshots. A user choice is always checked separately.
    """
    old = read_associations(results, before, bits)
    new = read_associations(results, after, bits)
    pending = {}
    for extension, field, previous, value in changes:
        if field != "Kind" or previous or not re.fullmatch(r"AppX[a-z0-9]{20,}", value, re.I):
            continue
        if any(v for k, v in old.get(extension, {}).items() if k != "Extension"):
            continue
        entry = new.get(extension, {})
        app = entry.get("App") or ""
        if app.startswith(("Microsoft.", "Clipchamp.")) or file_explorer_registration(results, after, extension, entry):
            pending[extension] = value.lower()
    if not pending:
        return set()

    def registered(stage):
        found = set()
        match_class = re.compile(r"\\Classes\\(AppX[a-z0-9]{20,})\b", re.I)
        with gzip.open(results / stage / "registry.gz", "rt", encoding="utf-8") as entries:
            for line in entries:
                match = match_class.search(line.split("\t", 1)[0])
                if match:
                    found.add(match[1].lower())
        return found

    arrived = registered(after) - registered(before)
    return {ext for ext, kind in pending.items() if kind in arrived}


def saved_viewer_entries(results, stage):
    """A third-party backup is not an installed handler. Require both parts, and the exact registry value types."""
    saved = set()
    offered = set()
    with gzip.open(results / stage / "registry.gz", "rt", encoding="utf-8") as entries:
        for line in entries:
            if VIEWER not in line:
                continue
            fields = line.rstrip("\n").split("\t")
            if len(fields) != 4:
                continue
            key, name, kind, value = fields
            if not key.startswith("HKCU\\Software\\Classes\\."):
                continue
            if (name, kind, value) == ("SageThumbs.bak", "String", VIEWER):
                saved.add(key)
            suffix = "\\OpenWithProgids"
            if key.endswith(suffix) and (name, kind, value) == (VIEWER, "None", ""):
                offered.add(key.removesuffix(suffix))
    return saved & offered


def saved_by_sagethumbs(results, before, after):
    present = saved_viewer_entries(results, before) & saved_viewer_entries(results, after)
    for key in present:
        yield f"+ {key}  [SageThumbs.bak]  {VIEWER}"
        yield f"+ {key}\\OpenWithProgids  [{VIEWER}]  "
