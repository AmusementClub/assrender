"""Run with VapourSynth's Python. Set ASSRENDER_PLUGIN to test a specific build."""

import os
from pathlib import Path
import tempfile
import unittest
import weakref

import vapoursynth as vs


def tracked_clip():
    def select_frame(n, f):
        return f

    clip = vs.core.std.BlankClip(width=64, height=64, format=vs.GRAY8, length=2)
    # The input node keeps its selector alive for as long as a native reference exists.
    return clip.std.ModifyFrame(clips=clip, selector=select_frame), weakref.ref(select_frame)


class FilterLifetimeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if plugin := os.environ.get("ASSRENDER_PLUGIN"):
            vs.core.std.LoadPlugin(path=str(Path(plugin).resolve()), altsearchpath=True,
                                   forcens="assrenderlifetime", forceid="test.assrender.lifetime")
            cls.plugin = vs.core.assrenderlifetime
        else:
            cls.plugin = vs.core.assrender

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.subtitle = self.folder / "cue.srt"
        self.subtitle.write_text("1\n00:00:00,000 --> 00:00:01,000\nHello\n", encoding="utf-8")

    def test_parse_error_releases_input(self):
        subtitle = self.folder / "invalid.ass"
        subtitle.write_text("Invalid subtitle\n", encoding="utf-8")
        clip, selector = tracked_clip()
        with self.assertRaisesRegex(vs.Error, "unable to parse ass text"):
            self.plugin.TextSub(clip, str(subtitle))
        del clip
        self.assertIsNone(selector())

    def test_timecodes_error_releases_input_and_file(self):
        for name, contents, error in [
            ("missing-header", "0\n40\n", "invalid timecodes file"),
            ("unsupported-version", "# timecode format v3\n", "invalid timecodes file"),
            ("missing-assume", "# timecode format v1\n", "error parsing timecodes file"),
            ("short-v2", "# timecode format v2\n0\n", "timecodes file had less frames than expected"),
        ]:
            with self.subTest(name=name):
                timecodes = self.folder / (name + ".txt")
                timecodes.write_text(contents, encoding="utf-8")
                clip, selector = tracked_clip()
                with self.assertRaisesRegex(vs.Error, error):
                    self.plugin.TextSub(clip, str(self.subtitle), vfr=str(timecodes))
                timecodes.unlink()
                del clip
                self.assertIsNone(selector())

    def test_filter_owns_input_until_destruction(self):
        timecodes = self.folder / "valid.txt"
        timecodes.write_text("# timecode format v2\n0\n40\n", encoding="utf-8")
        clip, selector = tracked_clip()
        rendered = self.plugin.TextSub(clip, str(self.subtitle), vfr=str(timecodes))
        del clip
        self.assertIsNotNone(selector())
        rendered.get_frame(1)
        del rendered
        self.assertIsNone(selector())


if __name__ == "__main__":
    unittest.main()
