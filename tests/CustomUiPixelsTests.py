#!/usr/bin/env python3
"""Check a --screenshot-frame capture of tests/fixtures/custom-ui (Pillow)."""
import json
import sys
from PIL import Image

image = Image.open(sys.argv[1]).convert('RGB')
scale = min(image.width / 1000, image.height / 600)
samples = {
    'green': ((150, 150), 'green'),
    'parent-left': ((90, 150), 'dark'),
    'parent-right': ((310, 150), 'dark'),
    'parent-top': ((150, 90), 'dark'),
    'parent-bottom': ((150, 260), 'dark'),
    'triangle': ((450, 130), 'red'),
    'triangle-left': ((410, 130), 'dark'),
    'triangle-right': ((590, 130), 'dark'),
    'deferred-red': ((130, 400), 'red'),
    'deferred-yellow': ((200, 400), 'yellow'),
    'deferred-blue': ((270, 400), 'blue'),
    'left-gap': ((177, 400), 'dark'),
    'right-gap': ((222, 400), 'dark'),
}
checks = {}
for name, ((x, y), color) in samples.items():
    r, g, b = image.getpixel((round(x * scale), round(y * scale)))
    checks[name] = {
        'dark': max(r, g, b) < 40,
        'red': r > 180 and g < 70 and b < 70,
        'green': g > 180 and r < 70 and b < 70,
        'blue': b > 180 and r < 70 and g < 70,
        'yellow': r > 180 and g > 180 and b < 70,
    }[color]
print(json.dumps({'passed': all(checks.values()), 'checks': checks}, indent=2))
sys.exit(0 if all(checks.values()) else 1)
