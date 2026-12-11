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
dart's white silhouette in place of Telegram's paper plane.

Run from anywhere: python tghub/icons.py   (needs Pillow)
"""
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

# The outline of the three facets together, for the monochrome silhouette.
OUTLINE = [(865.0, 180.6), (159.0, 367.4), (491.0, 434.0), (454.8, 524.8),
           (550.4, 505.0), (558.3, 843.4)]
# The dots the monochrome tray icon variants add, as in the official files.
MONOCHROME = {
    'tray_monochrome.svg': '',
    'tray_monochrome_attention.svg': '<circle class="error" fill="#f23c34" cx="3.9" cy="12.7" r="2.2"/>',
    'tray_monochrome_mute.svg': '<circle fill="#888888" cx="3.9" cy="12.7" r="2.2"/>',
}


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


if __name__ == '__main__':
    main()
