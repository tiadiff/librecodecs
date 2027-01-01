"""Checks on the host, without Windows or any download."""

import gzip
import json
from pathlib import Path
import tempfile
import unittest

import checks
import playback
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

    def test_only_the_label_entered_before_an_editor_arrived_can_be_given_up(self):
        path = r"HKLM\SOFTWARE\Classes\.test"
        receipt = r"HKLM\SOFTWARE\LibreCodecs"
        line = f"- {path}  [PerceivedType]  image"
        label = (path, "PerceivedType")
        claim = (receipt + r"\FileTypes", ".test")
        mime = (path, "Content Type")
        owner = (path, "(default)")
        installed = {label: ("String", "image"), claim: ("String", "image"), mime: ("String", "image/old"),
                     (receipt + r"\ContentTypes", ".test"): ("String", "image/old")}
        editor = {owner: ("String", "NewEditor"), mime: ("String", "application/new")}
        before = {**installed, **editor}
        check = checks.returned_own_label
        self.assertTrue(check(line, {}, installed, before, editor))
        self.assertFalse(check(line, {label: installed[label]}, installed, before, editor))
        self.assertFalse(check(line, {}, {**installed, claim: None}, before, editor))
        self.assertFalse(check(line, {}, installed, {**before, claim: None}, editor))
        self.assertFalse(check(line, {}, installed, {**before, label: ("String", "document")}, editor))
        self.assertFalse(check(line, {}, installed, before, {**editor, mime: None}))
        self.assertFalse(check(line, {}, installed, before, {**editor, owner: None}))
        self.assertFalse(check(line.replace("HKLM", "HKCU"), {}, installed, before, editor))
        self.assertFalse(check(line.replace("PerceivedType", "Content Type"), {}, installed, before, editor))

    def test_prior_metadata_in_both_views_is_not_expendable(self):
        removed = r"- HKLM\SOFTWARE\Classes\.vst  [Content Type]  application/vnd.visio"
        changed = r"~ HKLM\SOFTWARE\WOW6432Node\Explorer\KindMap  [.qoi]  Picture  =>  Video"
        user = r"- HKCU\Software\Classes\.svg  [PerceivedType]  image"
        extra = r"+ HKLM\SOFTWARE\Classes\.foo  [Content Type]  video/foo"
        default = r"~ HKLM\SOFTWARE\Classes\.foo  [(default)]  one  =>  two"
        self.assertEqual(checks.changed_file_types([removed, changed, user, extra, default]), [removed, changed, user])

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

    def test_inbox_file_explorer_needs_its_own_extension_and_registry_identity(self):
        guid = "c5e2524a-ea46-4f67-841f-6a9465d9d515"
        app = guid + "_cw5n1h2txyewy!App"
        kind = "AppX0123456789abcdefghijklmn"
        path = "HKCU\\Software\\Classes\\" + kind

        def additions(*, extension="." + guid, company="Microsoft Corporation", identity=app, existing=False,
                      previous=None, **new):
            self.put("before", Extension=extension, **(previous or {}))
            fields = {"Extension": extension, "Kind": kind, "App": app, "Name": "File Explorer"}
            self.put("after", **{**fields, **new})
            with gzip.open(self.folder / "before" / "registry.gz", "wt", encoding="utf-8") as log:
                if existing:
                    log.write(path + "\n")
            with gzip.open(self.folder / "after" / "registry.gz", "wt", encoding="utf-8") as log:
                log.write(path + "\n")
                log.write(f"{path}\\Application\tAppUserModelID\tString\t{identity}\n")
                log.write(f"{path}\\Application\tApplicationCompany\tString\t{company}\n")
            delta = checks.compare_associations(self.folder, "before", "after")
            return checks.newly_registered_apps(self.folder, "before", "after", 64, delta)

        self.assertEqual(additions(), {"." + guid})
        self.assertFalse(additions(existing=True))
        self.assertFalse(additions(extension=".svg"))
        self.assertFalse(additions(company="Other"))
        self.assertFalse(additions(identity=""))
        self.assertFalse(additions(App=guid + "_other!App"))
        self.assertFalse(additions(previous={"Program": "Editor"}))
        self.assertFalse(additions(previous={"OldThumbnails": "Old provider"}))
        self.assertFalse(additions(Thumbnails=checks.PHOTO))
        self.assertFalse(additions(OldThumbnails="New provider"))
        self.assertFalse(additions(Program="Editor"))

    def test_an_older_provider_may_replace_our_temporary_one_and_must_survive(self):
        self.put("clean")
        self.put("our", Thumbnails=checks.PHOTO)
        self.put("programs", Thumbnails=checks.PHOTO, OldThumbnails="From another program")
        self.put("after", OldThumbnails="From another program")

        def compare():
            return list(checks.wrong_thumbnails(self.folder, "programs", "after", installed_after="our", clean="clean"))

        self.assertFalse(compare())
        self.put("after")
        self.assertTrue(compare())
        self.put("after", OldThumbnails="Another replacement")
        self.assertTrue(compare())

    def test_a_sagethumbs_backup_is_not_an_active_registration(self):
        key = "HKCU\\Software\\Classes\\.pic"

        def save(stage, backup=True, kind="None", value=""):
            self.put(stage)
            with gzip.open(self.folder / stage / "registry.gz", "wt", encoding="utf-8") as output:
                if backup:
                    output.write(f"{key}\tSageThumbs.bak\tString\tLibreCodecs.Picture\n")
                output.write(f"{key}\\OpenWithProgids\tLibreCodecs.Picture\t{kind}\t{value}\n")

        save("prior")
        save("after")
        self.assertEqual(len(list(checks.saved_by_sagethumbs(self.folder, "prior", "after"))), 2)
        save("after", kind="String", value="LibreCodecs")
        self.assertFalse(list(checks.saved_by_sagethumbs(self.folder, "prior", "after")))
        save("prior", backup=False)
        save("after")
        self.assertFalse(list(checks.saved_by_sagethumbs(self.folder, "prior", "after")))

    def test_tones_distinguish_audio_from_a_click_and_noise(self):
        from array import array
        import math
        import random
        import tones

        for rate in (44100, 48000):
            rnd = random.Random(55)
            pcm = array("h")
            for n in range(rate // 2):
                pcm.append(int(4000 * math.sin(2 * math.pi * 440 * n / rate)))
                pcm.append(int(5500 * math.sin(2 * math.pi * 220 * n / rate)))
            self.assertEqual(tones.analyze(pcm.tobytes(), rate)["tones"], [220, 440])
            self.assertFalse(tones.analyze(pcm[:rate // 3].tobytes(), rate)["tones"])
            self.assertFalse(tones.analyze(bytes(2 * rate), rate)["tones"])
            noise = array("h", (rnd.randrange(-1500, 1500) for n in range(rate)))
            self.assertFalse(tones.analyze(noise.tobytes(), rate)["tones"])

    def test_virtual_output_ignores_earlier_playback(self):
        from array import array
        import math
        import tones
        import wave

        path = self.folder / "virtual.wav"
        rate = 48000
        samples = array("h", (int(5000 * math.sin(2 * math.pi * 660 * (n // 2) / rate)) for n in range(rate)))
        with wave.open(str(path), "wb") as audio:
            audio.setparams((2, 2, rate, 0, "NONE", "not compressed"))
            audio.writeframes(samples.tobytes())
            audio.writeframes(bytes(2 * rate))
        self.assertEqual(tones.endpoint(path, 0)["tones"], [660])
        self.assertFalse(tones.endpoint(path, 44 + 2 * rate)["tones"])

    def test_a_refusal_or_an_incomplete_measurement_is_not_a_fast_launch(self):
        self.assertFalse(playback.result(600, -1))
        self.assertFalse(playback.result(600, -2))
        self.assertFalse(playback.result(-1, 400))
        self.assertFalse(playback.result(500, 5400))
        self.assertTrue(playback.result(600, 680))
        self.assertEqual(playback.samples({"sound": [6000, 500, 900]}, "sound"), 900)
        with self.assertRaises(ValueError):
            playback.samples({"sound": [450]}, "sound")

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
