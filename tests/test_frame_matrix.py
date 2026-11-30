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

    def render(self, header, properties, *, colorspace=None, size=(1920, 1080), fmt=vs.YUV420P8,
               base_color=None, rectangles=((8, 8, "0000FF", 255), (64, 8, "FFFFFF", 255))):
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
"""
        for x, y, bgr, opacity in rectangles:
            # Clip inside the filled shape to give each edge pixel exact coverage.
            script += ("Dialogue: 0,0:00:00.00,0:00:10.00,Default,,0,0,0,,"
                       rf"{{\pos({x - 1},{y - 1})\clip({x},{y},{x + 32},{y + 32})"
                       rf"\1c&H{bgr}&\1a&H{255 - opacity:02X}&\p1}}"
                       "m 0 0 l 34 0 34 34 0 34\n")
        base = vs.core.std.BlankClip(width=width, height=height, format=fmt, length=1, color=base_color)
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

    def test_white_on_white_opacity_16bit(self):
        white = (60160, 32768, 32768)
        for opacity in (255, 128, 1):
            with self.subTest(opacity=opacity):
                clip = self.render("YCbCr Matrix: TV.709", [{}], size=(64, 64), fmt=vs.YUV420P16,
                                   base_color=white, rectangles=[(16, 16, "FFFFFF", opacity)])
                frame = clip.get_frame(0)
                self.assertEqual((frame[0][32, 32], frame[1][16, 16], frame[2][16, 16]), white)

    def test_subsampled_opacity_blend(self):
        opacity = 85
        for bits, fmt in [(16, vs.YUV420P16), (16, vs.YUV422P16), (8, vs.YUV420P8)]:
            maximum = (1 << bits) - 1
            # At the corner U lands on a half-integer in 4:2:2 and V does in 4:2:0.
            base = (maximum, maximum - 4, 2)
            # TV.709 grey 170 maps exactly to luma 16 + 219 * 170 / 255 and neutral chroma.
            subtitle = tuple(c << (bits - 8) for c in (162, 128, 128))
            clip = self.render("YCbCr Matrix: TV.709", [{}], size=(64, 64), fmt=fmt,
                               base_color=base, rectangles=[(15, 15, "AAAAAA", opacity)])
            frame = clip.get_frame(0)
            for plane, (src, dst) in enumerate(zip(subtitle, base)):
                sx = frame.format.subsampling_w if plane else 0
                sy = frame.format.subsampling_h if plane else 0
                sites = 1 << (sx + sy)
                divisor = 255 * sites
                # All luma sites are covered in the centre and just one at the odd corner.
                for xy, covered in [(32, sites), (15, 1)]:
                    with self.subTest(fmt=fmt, plane=plane, xy=xy):
                        weight = opacity * covered
                        total = weight * src + (divisor - weight) * dst
                        whole, remainder = divmod(total, divisor)
                        expected = whole + (2 * remainder >= divisor)
                        self.assertEqual(frame[plane][xy >> sy, xy >> sx], expected)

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
