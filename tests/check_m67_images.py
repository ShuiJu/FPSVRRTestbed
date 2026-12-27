"""Check M6.7 PNG screenshots; requires Pillow, not a C++ runtime dependency."""

import argparse
from pathlib import Path

from PIL import Image


def verify_review_label(image):
    # The 1920x1080 fixture's fixed heading "测试 - 对照 差值分布" uses the bundled
    # Chinese UI font. The ASCII hyphen is a short horizontal stroke; the old
    # missing glyph rendered as a taller question mark with a detached dot.
    if image.size != (1920, 1080):
        return
    glyph = image.convert('RGB').crop((51, 206, 61, 223))
    ink = {(x, y) for y in range(glyph.height) for x in range(glyph.width)
           if min(glyph.getpixel((x, y))) > 100}
    xs, ys = {x for x, _ in ink}, {y for _, y in ink}
    assert 3 <= len(xs) <= 6 and 1 <= len(ys) <= 2 and max(xs) - min(xs) + 1 == len(xs), (
        'm67_review.png: expected ASCII hyphen in 测试 - 对照 差值分布, not a fallback glyph', sorted(ink))
    print('m67_review.png: 测试 - 对照 差值分布; hyphen ROI contains a horizontal stroke, no fallback dot')


def verify(directory):
    with Image.open(directory / 'm67_blind.png') as blind:
        size = blind.size
        assert blind.format == 'PNG' and size[0] > 0 and size[1] > 0
        assert all(lo < hi for lo, hi in blind.convert('RGB').getextrema())
    for name in ('m67_vote.png', 'm67_review.png'):
        with Image.open(directory / name) as image:
            assert image.format == 'PNG' and image.size == size, name
            assert all(lo < hi for lo, hi in image.convert('RGB').getextrema()), name
            if name == 'm67_vote.png':
                assert image.convert('RGB').getpixel((size[0] // 16, size[1] // 16)) == (0, 0, 0), name
            else:
                verify_review_label(image)
    for step, code in [('02', 39), ('05', 63), ('10', 89)]:
        name = f'm67_gray{step}.png'
        with Image.open(directory / name) as image:
            assert image.format == 'PNG' and image.size == size, name
            pixels = image.convert('RGBA')
            target = (code, code, code, 255)
            w, h = pixels.size
            for u, v in [(0.5, 0.5), (.08, .08), (.88, .08), (.08, .88), (.88, .88), (.5, .15), (.48, .81)]:
                assert pixels.getpixel((int(w*u), int(h*v))) == target, (name, u, v)
            assert pixels.getextrema() == tuple((c, c) for c in target), name
            print(f'{name}: {w}×{h}, center + 6 ROIs + all pixels = RGBA{target}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    verify(parser.parse_args().directory)
