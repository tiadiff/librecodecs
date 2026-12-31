
"""What Windows knew about films and photos before LibreCodec, and afterwards."""
checks = machine.checks
stages = [folder.name for folder in sorted(RESULTS.iterdir()) if (folder / "registry.gz").exists()]
print("stages", stages)
WANTED = (".mkv", ".flac", ".heic", ".dng", ".flv", ".psd")
apps = {}
for stage in stages:
    entries = checks.read_registry(RESULTS, stage)
    print("\n####", stage)
    for (path, name), (kind, value) in entries.items():
        parts = path.split("\\")
        if len(parts) >= 4 and parts[1].upper() == "SOFTWARE" and parts[2] == "Classes" and parts[3].lower() in WANTED:
            if len(parts) == 4 or parts[4] == "OpenWithProgids":
                if name:
                    print("  ", path, f"[{name}] = {value[:90]}")
        if name == "AppUserModelID" and parts[-1] == "Application" and "Zune" in value:
            apps.setdefault(path, value)
print("\n", apps)
