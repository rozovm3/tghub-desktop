"""TGHub icons for the desktop client.

Renders our app icon (an orange faceted dart on black #0B0B0B, no circle) into
the files the official build uses for the exe, window, tray, notifications and
the Linux/macOS icon sets, so no code has to change for it. Geometry comes from
docs/brand/tghub-plane.svg of the TGHub repository, shared by all platforms:
three polygons in a 1024x1024 box (the dart takes about 60% of it), each
stroked 18 px with the background colour and round joins, which leaves the
thin gaps between the facets.

The second icon, "Speed lines" (docs/brand/tghub-plane-streaks.svg), is a
choice in Settings > TGHub: only its window, taskbar and tray pictures are
built (art/tghub_streaks_logo_256*.png), the exe keeps the main icon.

The monochrome tray icons (Settings > Advanced > Monochrome icon) get the
dart's white silhouette in place of Telegram's paper plane, and so does every
other picture inside the app that had the plane (API terms 2.4): the intro
cover (the facets and speed lines of the second icon, shaded like the plane
was), the centre of the login and profile QR codes, the unsupported message
notice, the macOS tray, the "airplane" folder icon, the phone animation in
Business > Location, the UWP package logos and the unused green icons.

Run from anywhere: python tghub/icons.py   (needs Pillow)
"""
import gzip
import glob
import json
import os
from PIL import Image, ImageDraw

BACKGROUND = (0x0B, 0x0B, 0x0B, 255)
STROKE = 18
FACETS = [
    ((0xFF, 0xB0, 0x40), [(865.0, 180.6), (159.0, 367.4), (491.0, 434.0)]),
    ((0xC9, 0x6F, 0x00), [(865.0, 180.6), (491.0, 434.0), (454.8, 524.8), (550.4, 505.0)]),
    ((0xFF, 0x90, 0x00), [(865.0, 180.6), (550.4, 505.0), (558.3, 843.4)]),
]
STREAKS = [
    ((0xC9, 0x6F, 0x00), [(365.7, 396.7), (407.2, 446.1), (159.0, 612.3)]),
    ((0xFF, 0x90, 0x00), [(433.8, 508.0), (475.3, 557.4), (162.9, 777.5)]),
    ((0xC9, 0x6F, 0x00), [(531.7, 594.5), (573.2, 643.9), (374.3, 768.6)]),
    ((0xFF, 0xB0, 0x40), [(865.0, 188.3), (175.5, 370.8), (499.7, 435.9)]),
    ((0xC9, 0x6F, 0x00), [(865.0, 188.3), (499.7, 435.9), (464.5, 524.4), (557.8, 505.1)]),
    ((0xFF, 0x90, 0x00), [(865.0, 188.3), (557.8, 505.1), (565.6, 835.7)]),
]
# The tray and title bar sizes draw the dart larger to stay readable: 1.3
# times the dart of the first icons, which the shared sources made 1.15
# times larger.
SMALL_ZOOM = 1.3 / 1.15
SUPERSAMPLE = 8

RESOURCES = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'Telegram', 'Resources')
ART = os.path.join(RESOURCES, 'art')
ICONS = os.path.join(RESOURCES, 'icons')
UWP = os.path.join(RESOURCES, 'uwp', 'AppX', 'Assets')
ANIMATIONS = os.path.join(RESOURCES, 'animations')

# The outline of the three facets together, for the monochrome silhouette.
OUTLINE = [(865.0, 180.6), (159.0, 367.4), (491.0, 434.0), (454.8, 524.8),
           (550.4, 505.0), (558.3, 843.4)]
# The dots the monochrome tray icon variants add, as in the official files.
MONOCHROME = {
    'tray_monochrome.svg': '',
    'tray_monochrome_attention.svg': '<circle class="error" fill="#f23c34" cx="3.9" cy="12.7" r="2.2"/>',
    'tray_monochrome_mute.svg': '<circle fill="#888888" cx="3.9" cy="12.7" r="2.2"/>',
}


# The dart takes the place of Telegram's plane in the pictures that had it:
# 95% of the plane's width, centred on the box the plane took there.
PLANE_WIDTH_SHARE = 0.95
# The plane's box in the pictures (1x pixels, or the units of the SVG).
PLANE_BOX = {
    'intro_cover': (100.0, 11.0, 192.67, 89.0),      # 202x143 intro_plane_*
    'intro_qr': (3.33, 8.0, 29.0, 29.33),            # 35x35 intro_qr_plane
    'mac_tray': (3.0, 5.0, 17.67, 17.33),            # 22x22 mac_tray_icon
    'folder': (5.0, 8.0, 29.0, 28.0),                # 36x36 folders_airplane
    'svg1000': (189.13, 301.0, 731.92, 750.8),       # plane_white.svg units
}
# plane_white.svg units to the phone animation's "Logo" layer: the plane path
# there is the same one, scaled and moved.
PHONE_LOTTIE = (0.0711196, -32.75085, 0.0711189, -37.40845)


def bounds(points):
    xs = [x for x, _ in points]
    ys = [y for _, y in points]
    return min(xs), min(ys), max(xs), max(ys)


def placement(box, polygons):
    """Maps points of polygons into box, as the dart takes the plane's place.

    Returns the mapping and its scale."""
    x0, y0, x1, y1 = box
    dx0, dy0, dx1, dy1 = bounds([p for points in polygons for p in points])
    scale = PLANE_WIDTH_SHARE * (x1 - x0) / (dx1 - dx0)
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    dcx, dcy = (dx0 + dx1) / 2, (dy0 + dy1) / 2
    return (lambda p: (cx + (p[0] - dcx) * scale, cy + (p[1] - dcy) * scale)), scale


def render(size, margin=0.0, radius=0.22, zoom=None, facets=FACETS):
    """The icon as a size x size RGBA image.

    margin: transparent border around the tile, as a fraction of size.
    radius: corner radius of the black tile, as a fraction of the tile.
    zoom: scale of the dart around the centre; by default larger for the
    small tray and title bar sizes, where it would be hard to read.
    """
    if zoom is None:
        zoom = SMALL_ZOOM if size <= 48 else 1.0
    big = size * SUPERSAMPLE
    image = Image.new('RGBA', (big, big), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    inset = round(big * margin)
    tile = big - 2 * inset
    draw.rounded_rectangle(
        (inset, inset, inset + tile - 1, inset + tile - 1),
        radius=round(tile * radius),
        fill=BACKGROUND)
    scale = tile / 1024.0
    width = max(1, round(STROKE * scale * zoom))
    for color, points in facets:
        mapped = [
            (inset + (512 + (x - 512) * zoom) * scale,
             inset + (512 + (y - 512) * zoom) * scale)
            for x, y in points]
        draw.polygon(mapped, fill=color + (255,))
        closed = mapped + [mapped[0]]
        draw.line(closed, fill=BACKGROUND, width=width)
        r = width / 2.0
        for x, y in mapped:
            draw.ellipse((x - r, y - r, x + r, y + r), fill=BACKGROUND)
    return image.resize((size, size), Image.LANCZOS)


def save(name, image):
    path = os.path.join(ART, name)
    image.save(path, optimize=True)
    print('wrote', os.path.normpath(path))


def save_monochrome():
    # 16x16, the dart 15 px wide around the centre, like the plane it replaces.
    scale = 15.0 / (max(x for x, _ in OUTLINE) - min(x for x, _ in OUTLINE))
    points = ' '.join(
        '%.2f,%.2f' % (8 + (x - 512) * scale, 8 + (y - 512) * scale)
        for x, y in OUTLINE)
    for name, extra in MONOCHROME.items():
        path = os.path.join(ICONS, name)
        with open(path, 'w', encoding='utf-8') as f:
            f.write('<?xml version="1.0" encoding="UTF-8"?>\n'
                    '<svg width="16px" height="16px" viewBox="0 0 16 16" version="1.1" '
                    'xmlns="http://www.w3.org/2000/svg">\n'
                    '    <polygon fill="#FFFFFF" points="%s"/>\n' % points
                    + ('    %s\n' % extra if extra else '')
                    + '</svg>\n')
        print('wrote', os.path.normpath(path))


def draw_mask(size, ratio, polygons, gap=0.0):
    """A white-on-black mask of size (1x pixels) for the given ratio.

    polygons are in 1x pixels; gap (1x pixels) is cut along each edge, which
    leaves gaps between facets like the strokes of the icon do."""
    factor = ratio * SUPERSAMPLE
    big = (round(size[0] * factor), round(size[1] * factor))
    image = Image.new('L', big, 0)
    draw = ImageDraw.Draw(image)
    width = round(gap * factor)
    for points in polygons:
        mapped = [(x * factor, y * factor) for x, y in points]
        draw.polygon(mapped, fill=255)
        if width > 0:
            draw.line(mapped + [mapped[0]], fill=0, width=width)
            r = width / 2.0
            for x, y in mapped:
                draw.ellipse((x - r, y - r, x + r, y + r), fill=0)
    return image.resize((round(size[0] * ratio), round(size[1] * ratio)), Image.LANCZOS)


def save_mask(name, size, polygons, gap=0.0, mode='RGBA'):
    """name@2x.png and name@3x.png too, in the mode of the file replaced."""
    for ratio, suffix in ((1, ''), (2, '@2x'), (3, '@3x')):
        mask = draw_mask(size, ratio, polygons, gap)
        if mode == 'RGBA':
            opaque = Image.new('L', mask.size, 255)
            image = Image.merge('RGBA', (mask, mask, mask, opaque))
        else:
            image = Image.merge('RGB', (mask, mask, mask))
        path = os.path.join(ICONS, name + suffix + '.png')
        image.save(path, optimize=True)
        print('wrote', os.path.normpath(path))


def silhouette(box):
    place, _ = placement(box, [OUTLINE])
    return [[place(p) for p in OUTLINE]]


def save_svg(name, view_box, size, box):
    points = ' '.join('%.2f,%.2f' % p for p in silhouette(box)[0])
    path = os.path.join(ICONS, name)
    with open(path, 'w', encoding='utf-8') as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n'
                '<svg width="%dpx" height="%dpx" viewBox="%s" version="1.1" '
                'xmlns="http://www.w3.org/2000/svg">\n'
                '    <polygon fill="#FFFFFF" points="%s"/>\n'
                '</svg>\n' % (size, size, view_box, points))
    print('wrote', os.path.normpath(path))


def save_planes():
    # The intro cover: four masks the palette colours, as for the plane.
    darts = [points for _, points in STREAKS[3:]]
    lines = [points for _, points in STREAKS[:3]]
    place, scale = placement(PLANE_BOX['intro_cover'], darts)
    layers = {
        'intro_plane_top': [darts[0]],    # the lightest facet
        'intro_plane_inner': [darts[2]],
        'intro_plane_outer': [darts[1]],  # the darkest facet
        'intro_plane_trace': lines,       # the speed lines
    }
    for name, polygons in layers.items():
        save_mask(name, (202, 143),
                  [[place(p) for p in points] for points in polygons],
                  gap=STROKE * scale)

    save_mask('intro_qr_plane', (35, 35), silhouette(PLANE_BOX['intro_qr']))
    save_mask('mac_tray_icon', (22, 22), silhouette(PLANE_BOX['mac_tray']))
    save_mask('folders/folders_airplane', (36, 36),
              silhouette(PLANE_BOX['folder']), mode='RGB')
    save_svg('folders/svg/folders_airplane.svg', '0 0 108 108', 36,
             tuple(3 * c for c in PLANE_BOX['folder']))
    save_svg('plane_white.svg', '0 0 1000 1000', 1000, PLANE_BOX['svg1000'])
    save_svg('chat/unsupported_plane.svg', '188.75 254.2 544 544', 20,
             PLANE_BOX['svg1000'])


def save_phone_animation():
    # Business > Location: a phone with the logo on its back, a circle with
    # the plane in "Group 2" of the "Logo" layer.
    path = os.path.join(ANIMATIONS, 'phone.tgs')
    with gzip.open(path, 'rb') as f:
        data = json.load(f)
    logo = next(l for l in data['layers'] if l.get('nm') == 'Logo')
    group = next(g for g in logo['shapes'] if g.get('nm') == 'Group 2')
    shape = next(i for i in group['it'] if i.get('ty') == 'sh')
    sx, tx, sy, ty = PHONE_LOTTIE
    points = [(round(x * sx + tx, 3), round(y * sy + ty, 3))
              for x, y in silhouette(PLANE_BOX['svg1000'])[0]]
    shape['ks'] = {'a': 0, 'k': {
        'i': [[0, 0]] * len(points),
        'o': [[0, 0]] * len(points),
        'v': [list(p) for p in points],
        'c': True,
    }}
    raw = json.dumps(data, separators=(',', ':'), ensure_ascii=False)
    with open(path, 'wb') as f:
        with gzip.GzipFile(fileobj=f, mode='wb', mtime=0) as z:
            z.write(raw.encode('utf-8'))
    print('wrote', os.path.normpath(path))


def save_package_logos():
    # The UWP package logos, sizes as in the files replaced: the tiles keep
    # a wider margin, the app list and taskbar sizes are the usual icon.
    for path in sorted(glob.glob(os.path.join(UWP, '*', '*.png'))):
        size = Image.open(path).size[0]
        if os.path.basename(path).startswith('logo150'):
            margin = 0.2
        else:
            margin = 0 if size <= 32 else 10 / 256
        render(size, margin=margin).save(path, optimize=True)
        print('wrote', os.path.normpath(path))
    # Not used by the code, kept in place of the green Telegram circles.
    save('icon_green.png', render(1024, margin=10 / 256))
    save('iconbig_green.png', render(256, margin=10 / 256))


def main():
    # Same transparent margins as the official files they replace.
    save('logo_256.png', render(256, margin=10 / 256))
    save('logo_256_no_margin.png', render(256))
    save('tghub_streaks_logo_256.png', render(256, margin=10 / 256, facets=STREAKS))
    save('tghub_streaks_logo_256_no_margin.png', render(256, facets=STREAKS))
    save('icon_round512@2x.png', render(1024, margin=50 / 1024))
    for base in (16, 32, 48, 64, 128, 256, 512):
        save('icon%d.png' % base, render(base, margin=(0 if base < 32 else 10 / 256)))
        save('icon%d@2x.png' % base, render(base * 2, margin=(0 if base < 32 else 10 / 256)))

    # The exe icon: each size rendered on its own, small ones without margin.
    sizes = [16, 24, 32, 48, 64, 128, 256]
    frames = [render(s, margin=(0 if s <= 32 else 10 / 256)) for s in sizes]
    path = os.path.join(ART, 'icon256.ico')
    frames[-1].save(path, format='ICO', sizes=[(s, s) for s in sizes], append_images=frames[:-1])
    print('wrote', os.path.normpath(path))

    save_monochrome()
    save_planes()
    save_phone_animation()
    save_package_logos()


if __name__ == '__main__':
    main()
