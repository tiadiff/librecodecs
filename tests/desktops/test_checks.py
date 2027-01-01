"""Checks on the host, without Windows or any download."""

import gzip
import json
from pathlib import Path
import tempfile
import unittest

import checks
import scenario


class Comparisons(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)

    def put(self, label, **fields):
        folder = self.folder / label
        folder.mkdir(exist_ok=True)
        entry = {"Extension": ".picture", "App": "", "Program": "", "Kind": "", "Name": "", "Thumbnails": "",
                 "OldThumbnails": ""}
        entry.update(fields)
        (folder / "associations-64.json").write_text(json.dumps([entry]), encoding="utf-8")

    def test_update_must_not_take_a_photo_from_photos(self):
        self.put("before", App="Microsoft.Windows.Photos_test!App", Kind="AppX")
        self.put("after", Kind=checks.VIEWER)
        self.assertEqual(len(list(checks.wrong_programs(self.folder, "before", "after"))), 1)
        self.put("after", App="Microsoft.Windows.Photos_test!App", Kind="AppX", Name="Photos")
        self.assertFalse(list(checks.wrong_programs(self.folder, "before", "after")))

    def test_a_new_program_must_survive_removal_but_not_our_own_offer(self):
        self.put("before", App="Microsoft.ZuneMusic_test!Music")
        self.put("top", App="Microsoft.ZuneMusic_test!Music")
        self.put("after")
        self.assertFalse(list(checks.wrong_programs(self.folder, "top", "after", installed_after="before")))
        self.put("top", Program="A third-party viewer")
        self.assertTrue(list(checks.wrong_programs(self.folder, "top", "after", installed_after="before")))

    def test_an_offer_to_play_a_video_can_yield_to_a_real_program(self):
        player = "Microsoft.ZuneVideo_test!App"
        self.put("clean")
        self.put("our", App=player)
        self.put("programs", App=player)
        self.put("next", Program="LibreOffice Calc")

        def compare():
            return list(checks.wrong_programs(self.folder, "programs", "next", installed_after="our", clean="clean"))

        self.assertFalse(compare())
        self.put("clean", App=player)
        self.assertTrue(compare())
        self.put("clean")
        self.put("programs", Program="Third party")
        self.assertTrue(compare())

    def test_a_photo_provider_we_lent_windows_has_to_go_only_if_we_added_it(self):
        self.put("clean")
        self.put("our", Thumbnails=checks.PHOTO)
        self.put("programs", Thumbnails=checks.PHOTO)
        self.put("after")
        def compare():
            return list(checks.wrong_thumbnails(self.folder, "programs", "after", installed_after="our", clean="clean"))
        self.assertFalse(compare())
        self.put("clean", Thumbnails=checks.PHOTO)
        self.assertTrue(compare())
        self.put("clean", OldThumbnails="Third party")
        self.assertTrue(compare())
        self.put("clean")
        self.put("programs", Thumbnails="Third party")
        self.assertTrue(compare())
        self.put("programs", Thumbnails=checks.PHOTO)
        self.put("our")
        self.assertTrue(compare())

    def test_an_embedded_thumbnail_is_optional_but_the_provider_must_come_back(self):
        self.put("before", Thumbnails=min(checks.EMBEDDED))
        self.put("with", Thumbnails=checks.OURS)
        self.put("after")
        self.assertFalse(list(checks.wrong_thumbnails(self.folder, "before", "with")))
        self.assertTrue(checks.compare_associations(self.folder, "before", "after"))

    def test_both_interfaces_of_the_other_program_count(self):
        self.put("after", Thumbnails=checks.OURS)
        for interface in ("Thumbnails", "OldThumbnails"):
            self.put("before", **{interface: "{4A34B3E3-F50E-4FF6-8979-7E4176466FF2}"})
            self.assertEqual(len(list(checks.wrong_thumbnails(self.folder, "before", "after"))), 1)

    def test_a_registration_is_not_just_a_name_in_the_registry(self):
        self.assertTrue(checks.is_ours("HKLM\\Classes\\librecodecs.Picture"))
        self.assertTrue(checks.is_ours(checks.OURS.lower()))
        self.assertFalse(checks.is_ours(checks.PHOTO))

    def test_a_new_failure_or_a_missing_real_photo_is_not_a_baseline_refusal(self):
        missing = {"picture.crw": "0x80070490", "picture.nef": "0x80070490", "real.nef": "0x80070490"}
        self.assertEqual(checks.raw_refusals(True, missing, missing), {"picture.crw", "picture.nef"})
        self.assertFalse(checks.raw_refusals(False, missing, missing))
        self.assertFalse(checks.raw_refusals(True, {}, missing))
        self.assertFalse(checks.raw_refusals(True, missing, {"picture.crw": "0x80070005"}))

    def test_new_apps_are_proven_in_both_the_registry_and_associations(self):
        kind = "AppX0123456789abcdefghijklmn"
        self.put("before")
        self.put("after", Kind=kind, App="Microsoft.Outlook_test!App")

        def install(stage, record):
            with gzip.open(self.folder / stage / "registry.gz", "wt", encoding="utf-8") as log:
                log.write(record + "\n")

        def extra():
            delta = checks.compare_associations(self.folder, "before", "after")
            return checks.newly_registered_apps(self.folder, "before", "after", 64, delta)

        record = "HKCU\\Software\\Classes\\" + kind
        install("before", "")
        install("after", "")
        self.assertFalse(extra())
        install("after", record)
        self.assertEqual(extra(), {".picture"})
        install("before", record)
        self.assertFalse(extra())
        install("before", "")
        self.put("before", Program="An editor")
        self.assertFalse(extra())
        self.put("before", OldThumbnails="Some provider")
        self.assertFalse(extra())

    def test_the_file_list_is_unambiguous(self):
        files = json.loads(Path(__file__).with_name("files.json").read_text(encoding="utf-8"))
        self.assertGreaterEqual(len(files), 100)
        self.assertEqual(len({entry["name"].lower() for entry in files}), len(files))
        for entry in files:
            self.assertEqual(Path(entry["name"]).name, entry["name"])
            self.assertTrue(entry["address"].startswith("https://raw.githubusercontent.com/"))
            self.assertRegex(entry["sha256"], "^[a-f0-9]{64}$")
        for example in scenario.DOUBLE_CLICKS:
            path = Path(__file__).resolve().parents[1] / example.replace("\\", "/")
            if path.parent.name == "real":
                self.assertIn(path.name, {entry["name"] for entry in files})
            else:
                self.assertTrue(path.is_file(), str(path))
