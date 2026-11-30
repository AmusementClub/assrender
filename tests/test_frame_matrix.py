"""Run with VapourSynth's Python. Set ASSRENDER_PLUGIN to test a specific build."""

import os
from pathlib import Path
import tempfile
import unittest

import vapoursynth as vs


class FrameMatrixTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        core = vs.core
        if plugin := os.environ.get("ASSRENDER_PLUGIN"):
            core.std.LoadPlugin(path=str(Path(plugin).resolve()), altsearchpath=True,
                                forcens="assrendertest", forceid="test.assrender")
            cls.plugin = core.assrendertest
        else:
            cls.plugin = core.assrender

    def render(self, header, properties, *, colorspace=None, size=(1920, 1080), fmt=vs.YUV420P8):
        width, height = size
        script = rf"""[Script Info]
ScriptType: v4.00+
PlayResX: {width}
PlayResY: {height}
{header}
[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Arial,20,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,0,0,7,0,0,0,1
[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
Dialogue: 0,0:00:00.00,0:00:10.00,Default,,0,0,0,,{{\pos(8,8)\1c&H0000FF&\p1}}m 0 0 l 32 0 32 32 0 32
Dialogue: 0,0:00:00.00,0:00:10.00,Default,,0,0,0,,{{\pos(64,8)\1c&HFFFFFF&\p1}}m 0 0 l 32 0 32 32 0 32
"""
        base = vs.core.std.BlankClip(width=width, height=height, format=fmt, length=1)
        base = base.std.RemoveFrameProps(props=["_Matrix", "_ColorRange"])
        clip = vs.core.std.Splice([base.std.SetFrameProps(**props) if props else base
                                   for props in properties])
        with tempfile.TemporaryDirectory() as folder:
            subtitle = Path(folder) / "rectangles.ass"
            subtitle.write_text(script, encoding="utf-8")
            return self.plugin.TextSub(clip, str(subtitle), colorspace=colorspace)

    def check_luma(self, clip, expected):
        self.assertEqual(clip.num_frames, len(expected))
        for n, pair in enumerate(expected):
            with self.subTest(frame=n):
                frame = clip.get_frame(n)
                self.assertEqual((frame[0][20, 20], frame[0][20, 76]), pair)

    def test_static_bitmap_follows_range_and_matrix_changes(self):
        props = [{"_Matrix": m, "_ColorRange": r} for m, r in [(1, 1), (1, 0), (1, 1), (6, 1)]]
        clip = self.render("YCbCr Matrix: None", props)
        red = [(63, 102, 240), (54, 99, 255), (63, 102, 240), (81, 90, 240)]
        for n, (red_yuv, white_y) in enumerate(zip(red, [235, 255, 235, 235])):
            with self.subTest(frame=n):
                frame = clip.get_frame(n)
                self.assertEqual((frame[0][20, 20], frame[1][10, 10], frame[2][10, 10]), red_yuv)
                self.assertEqual((frame[0][20, 76], frame[1][10, 38], frame[2][10, 38]),
                                 (white_y, 128, 128))

    def test_high_depth_none_preserves_rgb(self):
        props = [{"_Matrix": 1, "_ColorRange": r} for r in (0, 1)]
        for bits, fmt in [(10, vs.YUV420P10), (12, vs.YUV420P12),
                          (14, vs.YUV420P14), (16, vs.YUV420P16)]:
            clip = self.render("YCbCr Matrix: None", props, size=(128, 64), fmt=fmt)
            rgb = clip.resize.Point(format=vs.RGB24)
            for n, white_y in enumerate([(1 << bits) - 1, 235 << (bits - 8)]):
                with self.subTest(bits=bits, frame=n):
                    frame = clip.get_frame(n)
                    neutral = 1 << (bits - 1)
                    self.assertEqual((frame[0][20, 76], frame[1][10, 38], frame[2][10, 38]),
                                     (white_y, neutral, neutral))
                    decoded = rgb.get_frame(n)
                    self.assertEqual(tuple(decoded[p][20, 76] for p in range(3)), (255, 255, 255))
                    self.assertEqual(tuple(decoded[p][20, 20] for p in range(3)), (255, 0, 0))

    def test_independent_fallbacks(self):
        props = [{"_Matrix": 6}, {"_ColorRange": 1}, {"_Matrix": 2, "_ColorRange": 1},
                 {"_Matrix": 10, "_ColorRange": 1}, {"_Matrix": 6, "_ColorRange": 2}, {}]
        self.check_luma(self.render("YCbCr Matrix: None", props),
                        [(76, 255), (63, 235), (63, 235), (63, 235), (76, 255), (54, 255)])
        self.check_luma(self.render("YCbCr Matrix: None", [{}, {"_ColorRange": 1}], size=(720, 576)),
                        [(76, 255), (81, 235)])

    def test_other_supported_matrix_coefficients(self):
        props = [{"_Matrix": m, "_ColorRange": 1} for m in [4, 5, 7, 9]]
        self.check_luma(self.render("YCbCr Matrix: None", props),
                        [(82, 235), (81, 235), (62, 235), (74, 235)])

    def test_fixed_headers_and_overrides(self):
        props = [{"_Matrix": 1, "_ColorRange": 1}, {"_Matrix": 6, "_ColorRange": 0}]
        for header, option, expected in [
            ("YCbCr Matrix: TV.601", None, [(81, 235)] * 2),
            ("YCbCr Matrix: PC.709", None, [(54, 255)] * 2),
            ("", None, [(81, 235)] * 2),
            ("Video Colorspace: Rec709", None, [(63, 235)] * 2),
            ("Video Colorspace: Rec709\nYCbCr Matrix: None", None, [(63, 235), (76, 255)]),
            ("YCbCr Matrix: None", "guess", [(54, 255)] * 2),
            ("YCbCr Matrix: TV.601", "guess", [(54, 255)] * 2),
            ("YCbCr Matrix: TV.601", "none", [(63, 235), (76, 255)]),
            ("YCbCr Matrix: None", "TV.601", [(81, 235)] * 2),
        ]:
            with self.subTest(header=header, colorspace=option):
                self.check_luma(self.render(header, props, colorspace=option), expected)

    def test_legacy_hint_with_unrecognized_matrix(self):
        props = [{"_Matrix": 1, "_ColorRange": r} for r in (1, 0)]
        for header in ["YCbCr Matrix: unknown\nVideo Colorspace: None",
                       "Video Colorspace: None\nYCbCr Matrix: unknown"]:
            with self.subTest(header=header):
                self.check_luma(self.render(header, props), [(63, 235), (54, 255)])

    def test_rgb(self):
        clip = self.render("YCbCr Matrix: None", [{"_Matrix": 6, "_ColorRange": 1}], fmt=vs.RGB24)
        frame = clip.get_frame(0)
        self.assertEqual(tuple(frame[p][20, 20] for p in range(3)), (255, 0, 0))
        self.assertEqual(tuple(frame[p][20, 76] for p in range(3)), (255, 255, 255))


if __name__ == "__main__":
    unittest.main()
