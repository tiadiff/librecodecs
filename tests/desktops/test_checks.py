"""Checks on the host, without Windows or any download."""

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
            self.assertTrue(path.is_file(), str(path))
