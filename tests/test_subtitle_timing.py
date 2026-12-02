"""Run with VapourSynth's Python. Set ASSRENDER_PLUGIN to test a specific build."""

import os
from pathlib import Path
import tempfile
import unittest

import vapoursynth as vs


class SubtitleTimingTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if plugin := os.environ.get("ASSRENDER_PLUGIN"):
            vs.core.std.LoadPlugin(path=str(Path(plugin).resolve()), altsearchpath=True,
                                   forcens="assrendertiming", forceid="test.assrender.timing")
            cls.plugin = vs.core.assrendertiming
        else:
            cls.plugin = vs.core.assrender
        cls.base = vs.core.std.BlankClip(width=64, height=32, format=vs.GRAY8, color=[0],
                                         length=6, fpsnum=10, fpsden=1)

    def assert_visible_cues(self, cue_count, expected, *, base=None, **timings):
        # Draw each cue at its own position so simultaneous cues can be distinguished.
        positions = [4 + 16 * i for i in range(cue_count)]
        text = [rf"{{\an7\pos({x},4)\bord0\shad0\p1}}m 0 0 l 12 0 12 12 0 12" for x in positions]
        clip = self.plugin.Subtitle(self.base if base is None else base, text=text, **timings)
        self.assertEqual(clip.num_frames, len(expected))
        for n, cues in enumerate(expected):
            with self.subTest(frame=n):
                frame = clip.get_frame(n)
                visible = tuple(i for i, x in enumerate(positions) if frame[0][8, x + 4] > 128)
                self.assertEqual(visible, cues)

    def test_subcentisecond_frame_boundaries(self):
        for fpsnum, fpsden in [(120, 1), (240, 1), (240000, 1001)]:
            with self.subTest(fpsnum=fpsnum, fpsden=fpsden):
                base = self.base.std.AssumeFPS(fpsnum=fpsnum, fpsden=fpsden)
                self.assert_visible_cues(3, [(), (0,), (1,), (1,), (), (2,)], base=base,
                                         start=[1, 2, 5], end=[2, 4, 6])

    def test_vfr_uses_frame_timestamps(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "timecodes.txt"
            for version, data in [(1, "Assume 25\n1,2,100\n3,4,20\n"),
                                  (2, "0\n300\n310\n320\n360\n470\n"),
                                  (2, "-350\n-50\n-40\n-30\n10\n120\n")]:
                with self.subTest(version=version, data=data):
                    path.write_text(f"# timecode format v{version}\n{data}", encoding="ascii")
                    self.assert_visible_cues(3, [(), (0,), (0,), (1,), (), (2,)], vfr=str(path),
                                             start=[1, 3, 5], end=[3, 4, 6])

    def test_last_vfr_frame_duration_controls_fade_out(self):
        text = r"{\an7\pos(4,4)\bord0\shad0\fad(0,200)\p1}m 0 0 l 12 0 12 12 0 12"
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "timecodes.txt"
            last_pixel = []
            for end in ["", "520\n", "600\n"]:
                path.write_text("# timecode format v2\n0\n100\n200\n300\n400\n500\n \t\n" + end, encoding="ascii")
                clip = self.plugin.Subtitle(self.base, text=text, vfr=str(path))
                last_pixel.append(clip.get_frame(5)[0][8, 8])
        # With no explicit endpoint, the preceding 100 ms interval gives the same fade as 600 ms.
        inferred, short, full = last_pixel
        self.assertGreater(short, 0)
        self.assertLess(short, inferred)
        self.assertEqual(inferred, full)

    def test_surplus_pairs_are_ignored(self):
        self.assert_visible_cues(2, [(), (0,), (0,), (), (1,), ()],
                                 start=[1, 4, 0], end=[3, 5, 6])

    def test_missing_pairs_reuse_last_complete_pair(self):
        for starts, ends in [([1, 3], [2, 5]), ([1, 3, 0], [2, 5]), ([1, 3], [2, 5, 6])]:
            with self.subTest(start=starts, end=ends):
                self.assert_visible_cues(3, [(), (0,), (), (1, 2), (1, 2), ()],
                                         start=starts, end=ends)

    def test_no_complete_pair_uses_whole_clip(self):
        for timings in [{}, {"start": [2]}, {"end": [4]}]:
            with self.subTest(timings=timings):
                self.assert_visible_cues(2, [(0, 1)] * 6, **timings)


if __name__ == "__main__":
    unittest.main()
