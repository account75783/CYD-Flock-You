#!/usr/bin/env python3
"""Checks the frames written by the display test driver. Standard library only.

usage: check.py <frames dir> [<screens dir>]

Checks on every frame that was drawn from scratch:
  off-screen    text that runs past the edge of the screen
  out-of-box    text that runs past the box or bar it was drawn in
  text-on-text  two texts whose character cells overlap
  painted-over  text that a later box, frame or line paints over
  box-overlap   two boxes that partly overlap
Checks on the once-a-second refresh:
  leftover      pixels that differ between "values changed while the screen
                stayed up" and a fresh drawing of the same end state
  flicker       pixels that changed during a refresh with nothing new to show
  overlay       an overlay that is painted again while it is already up

With a screens dir, every screen is also saved there as a PNG, twice its size.
Exit status 1 if anything was found.
"""
import json
import os
import struct
import sys
import zlib


def inter(a, b):
    x0 = max(a['x'], b['x'])
    y0 = max(a['y'], b['y'])
    x1 = min(a['x'] + a['w'], b['x'] + b['w'])
    y1 = min(a['y'] + a['h'], b['y'] + b['h'])
    return x1 > x0 and y1 > y0


def inside(a, b, inset=0):
    return (a['x'] >= b['x'] + inset and a['y'] >= b['y'] + inset and
            a['x'] + a['w'] <= b['x'] + b['w'] - inset and
            a['y'] + a['h'] <= b['y'] + b['h'] - inset)


def last_clear(ops, W, H):
    """Index after the last fill that covers the whole screen."""
    idx = 0
    for i, o in enumerate(ops):
        if o['k'] == 'fill' and o['x'] <= 0 and o['y'] <= 0 and o['w'] >= W and o['h'] >= H:
            idx = i + 1
    return idx


def static_findings(fr):
    W, H = fr['w'], fr['h']
    ops = fr['ops'][last_clear(fr['ops'], W, H):]
    out = []
    screen = {'x': 0, 'y': 0, 'w': W, 'h': H}
    fills = [(i, o) for i, o in enumerate(ops) if o['k'] == 'fill']
    texts = [(i, o) for i, o in enumerate(ops) if o['k'] == 'text' and o['w'] > 0]
    for i, t in texts:
        label = '"%s" size %d at %d,%d (%dx%d)' % (t['t'], t['s'], t['x'], t['y'], t['w'], t['h'])
        if not inside(t, screen):
            over_r = t['x'] + t['w'] - W
            over_b = t['y'] + t['h'] - H
            out.append(('off-screen', '%s runs %s' % (label, ', '.join(x for x in (
                '%d px past the right edge' % over_r if over_r > 0 else '',
                '%d px past the bottom' % over_b if over_b > 0 else '',
                'past the left edge' if t['x'] < 0 else '',
                'past the top' if t['y'] < 0 else '') if x))))
        # the box this text sits in: the last fill drawn before it that holds its origin
        holder = None
        for j, f in fills:
            if j < i and f['x'] <= t['x'] < f['x'] + f['w'] and f['y'] <= t['y'] < f['y'] + f['h']:
                holder = f
        if holder is not None:
            where = 'its box %d,%d %dx%d' % (holder['x'], holder['y'], holder['w'], holder['h'])
            if not inside(t, holder):
                over = t['x'] + t['w'] - (holder['x'] + holder['w'])
                overb = t['y'] + t['h'] - (holder['y'] + holder['h'])
                out.append(('out-of-box', '%s leaves %s by %s' % (label, where, ', '.join(
                    x for x in ('%d px right' % over if over > 0 else '',
                                '%d px down' % overb if overb > 0 else '') if x))))
            elif not inside(t, holder, 1) and holder['w'] < W:
                out.append(('out-of-box', '%s touches the border of %s' % (label, where)))
        for j, o in enumerate(ops):
            if j > i and o['k'] in ('fill', 'frame', 'line') and inter(t, o):
                if o['k'] == 'frame' and inside(t, o, 1):
                    continue          # the outline of the box around it
                out.append(('painted-over', '%s is painted over by a later %s at %d,%d %dx%d' % (
                    label, o['k'], o['x'], o['y'], o['w'], o['h'])))
                break
        for j, u in texts:
            if j > i and inter(t, u):
                out.append(('text-on-text', '%s and "%s" size %d at %d,%d (%dx%d) overlap' % (
                    label, u['t'], u['s'], u['x'], u['y'], u['w'], u['h'])))
    for a in range(len(fills)):
        for b in range(a + 1, len(fills)):
            fa, fb = fills[a][1], fills[b][1]
            if inter(fa, fb) and not inside(fa, fb) and not inside(fb, fa):
                out.append(('box-overlap', 'boxes %d,%d %dx%d and %d,%d %dx%d partly overlap' % (
                    fa['x'], fa['y'], fa['w'], fa['h'], fb['x'], fb['y'], fb['w'], fb['h'])))
    return out


def read_ppm(path):
    data = open(path, 'rb').read()
    parts = data.split(b'\n', 3)          # P6, "W H", 255, pixels
    w, h = (int(v) for v in parts[1].split())
    return w, h, parts[3]


def count_diff(pa, pb):
    wa, ha, a = read_ppm(pa)
    wb, hb, b = read_ppm(pb)
    if (wa, ha) != (wb, hb):
        return wa * ha, None
    if a == b:
        return 0, None
    n = 0
    box = [wa, ha, -1, -1]
    for y in range(ha):
        ra = a[y * wa * 3:(y + 1) * wa * 3]
        rb = b[y * wa * 3:(y + 1) * wa * 3]
        if ra == rb:
            continue
        for x in range(wa):
            if ra[x * 3:x * 3 + 3] != rb[x * 3:x * 3 + 3]:
                n += 1
                box[0] = min(box[0], x); box[1] = min(box[1], y)
                box[2] = max(box[2], x); box[3] = max(box[3], y)
    return n, box


def write_png(path, w, h, rgb, scale=2):
    rows = []
    for y in range(h):
        row = rgb[y * w * 3:(y + 1) * w * 3]
        if scale > 1:
            row = b''.join(row[i:i + 3] * scale for i in range(0, len(row), 3))
        rows.extend([b'\x00' + row] * scale)

    def chunk(tag, body):
        return struct.pack('>I', len(body)) + tag + body + struct.pack('>I', zlib.crc32(tag + body) & 0xffffffff)

    png = (b'\x89PNG\r\n\x1a\n' +
           chunk(b'IHDR', struct.pack('>IIBBBBB', w * scale, h * scale, 8, 2, 0, 0, 0)) +
           chunk(b'IDAT', zlib.compress(b''.join(rows), 9)) +
           chunk(b'IEND', b''))
    open(path, 'wb').write(png)


def main():
    d = sys.argv[1]
    screens_dir = sys.argv[2] if len(sys.argv) > 2 else None
    frames = json.load(open(os.path.join(d, 'manifest.json')))
    by_name = {f['name']: f for f in frames}
    problems = 0

    # alerts paint the whole screen too, so their layout is checked like a fresh screen
    scratch = [f for f in frames
               if (f['kind'] in ('full', 'ref') and f['group'] in ('static', 'rotate', 'fuzz'))
               or f['group'] == 'overlay']
    print('== layout (%d frames drawn from scratch)' % len(scratch))
    seen = {}
    for f in scratch:
        for kind, msg in static_findings(f):
            seen.setdefault((kind, msg, f['w']), []).append(f['name'])
    for (kind, msg, w), names in sorted(seen.items()):
        problems += 1
        print('  [%s] %s: %s\n      in %d frame(s): %s' % (
            kind, 'landscape' if w > 240 else 'portrait', msg, len(names),
            ', '.join(names[:4]) + (' ...' if len(names) > 4 else '')))
    if not seen:
        print('  nothing found')

    changes = [f for f in frames if f['kind'] == 'incr' and f['group'] == 'change']
    print('== leftovers (%d changes of values on a standing screen, each compared with a fresh drawing)' % len(changes))
    found = False
    for f in changes:
        ref = by_name.get(f['name'] + '_ref')
        if not ref:
            continue
        n, box = count_diff(os.path.join(d, f['name'] + '.ppm'), os.path.join(d, ref['name'] + '.ppm'))
        if n:
            found = True
            problems += 1
            where = ', inside %d,%d..%d,%d' % tuple(box) if box else ''
            print('  [leftover] %s: %d pixels differ%s' % (f['name'], n, where))
    if not found:
        print('  nothing found')

    print('== refresh with nothing changed (pixels sent to the panel, and how many of them changed anything)')
    for f in frames:
        if f['group'] == 'idle':
            total = f['w'] * f['h']
            print('  %-32s %6d sent (%2d%% of the screen), %d changed' % (
                f['name'], f['written'], round(100.0 * f['written'] / total), f['changed']))
            if f['changed']:
                problems += 1
                print('  [flicker] %s: %d pixels changed although nothing new was shown' % (f['name'], f['changed']))
    for f in frames:
        if f['group'] == 'overlay-repeat' and f['written']:
            problems += 1
            print('  [overlay] %s: painted again while it was up (%d pixels)' % (f['name'], f['written']))

    if screens_dir:
        os.makedirs(screens_dir, exist_ok=True)
        n = 0
        for f in frames:
            if f['group'] in ('static', 'overlay'):
                w, h, rgb = read_ppm(os.path.join(d, f['name'] + '.ppm'))
                write_png(os.path.join(screens_dir, f['name'] + '.png'), w, h, rgb)
                n += 1
        print('== %d screens saved to %s' % (n, screens_dir))

    print('findings: %d' % problems)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
