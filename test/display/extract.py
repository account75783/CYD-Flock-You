#!/usr/bin/env python3
"""Pull the display code out of the firmware's main.cpp, unchanged, so it can
be compiled on a desktop against the real TFT_eSPI library.

usage: extract.py path/to/main.cpp out.inc
       extract.py --flags path/to/platformio.ini   (prints the -D flags of [env:cyd])

It finds things by name and by two markers in main.cpp: the display state
block starts after the line "static TinyGPSPlus phoneGps;" and ends before
the phone link (BLE) state. If main.cpp is reorganised, adjust it here.
"""
import re
import sys

FUNC_NAMES = re.compile(
    r'^(?:static\s+)(?:inline\s+)?[\w:<>\*&\s]+?[\s\*&]'
    r'(cydDraw\w*|cydUi\w*|cydFormatClock|cydGpsFresh|cydBoolColor|channelModeName|'
    r'cydInitTouch|cydInitDisplay|cydSetDisplayRotation)\s*\(')

GLOBAL_NAMES = [
    'cydScreenW', 'cydScreenH', 'fyDetCount', 'currentChannel', 'fyWifiFailed',
    'bleFlockDetCount', 'bleFlockScanning', 'cydBleClientConnected',
]

DEFINE_RE = re.compile(
    r'^#define\s+(CYD_\w+|CHANNEL_MODE\w*|SINGLE_CHANNEL|FY_FW_VERSION|'
    r'GEAR_NONE|GEAR_AXON|GEAR_MOTOROLA)\b')


def match_braces(text, start):
    """Index just past the '}' that closes the first '{' at or after start."""
    i = text.index('{', start)
    depth = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == '/' and text.startswith('//', i):
            i = text.index('\n', i)
            continue
        if c == '/' and text.startswith('/*', i):
            i = text.index('*/', i) + 2
            continue
        if c == '"' or c == "'":
            q = c
            i += 1
            while text[i] != q:
                if text[i] == '\\':
                    i += 1
                i += 1
            i += 1
            continue
        if c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    raise ValueError('unbalanced braces')


def print_flags(ini_path):
    """The -D flags of [env:cyd], which configure TFT_eSPI for the CYD panel."""
    flags = []
    section = None
    for line in open(ini_path, encoding='utf-8'):
        m = re.match(r'^\[(.+)\]\s*$', line)
        if m:
            section = m.group(1)
            continue
        line = line.strip()
        if section == 'env:cyd' and line.startswith('-D'):
            name = line[2:].split('=')[0]
            # smooth fonts need a file system and CORE_DEBUG_LEVEL the ESP32 core
            if name not in ('SMOOTH_FONT', 'CORE_DEBUG_LEVEL'):
                flags.append(line)
    print(' '.join(flags))


def main():
    if sys.argv[1] == '--flags':
        print_flags(sys.argv[2])
        return
    src_path, out_path = sys.argv[1], sys.argv[2]
    src = open(src_path, encoding='utf-8').read()
    lines = src.split('\n')
    out = ['// Extracted from %s by extract.py. Do not edit.' % src_path, '']

    # feature switches for the test driver
    for ident, macro in (('cydGearBannerVendor', 'SIM_HAVE_GEAR'),
                         ('fyWifiFailed', 'SIM_HAVE_WIFI_FAILED'),
                         ('cydFlashPainted', 'SIM_HAVE_FLASH_PAINTED')):
        if re.search(r'\b%s\b' % ident, src):
            out.append('#define %s 1' % macro)
    out.append('')

    # the display state block
    start = next(i for i, l in enumerate(lines) if l.startswith('static TinyGPSPlus phoneGps;')) + 1
    end = next(i for i in range(start, len(lines))
               if re.match(r'^static BLE(Server|Characteristic)\*', lines[i])
               or lines[i].startswith('// ── Phone link'))
    state_block = lines[start:end]

    # one-line macros (first definition wins; the CYD branch comes first)
    seen = set()
    out.append('// ---- macros')
    for i, l in enumerate(lines):
        if start <= i < end:
            continue
        m = DEFINE_RE.match(l)
        if m and m.group(1) not in seen and not l.rstrip().endswith('\\'):
            seen.add(m.group(1))
            out.append(l)
    out.append('')

    # single globals declared outside the state block
    out.append('// ---- globals')
    for name in GLOBAL_NAMES:
        pat = re.compile(r'^static\s+[\w\s]*\b%s\b\s*(=[^;(]*)?;' % name)
        for i, l in enumerate(lines):
            if start <= i < end:
                continue
            if pat.match(l):
                out.append(l)
                break
    out.append('')
    out.append('// ---- display state block')
    out.extend(state_block)
    out.append('')

    # functions, in source order
    out.append('// ---- functions')
    pos = 0
    offsets = []
    for l in lines:
        offsets.append(pos)
        pos += len(l) + 1
    got = []
    for i, l in enumerate(lines):
        m = FUNC_NAMES.match(l)
        if not m:
            continue
        # a prototype ends with ';' before any '{'
        stmt_end = src.find(';', offsets[i])
        brace = src.find('{', offsets[i])
        if stmt_end != -1 and (brace == -1 or stmt_end < brace):
            continue
        end_idx = match_braces(src, offsets[i])
        out.append('#line %d "%s"' % (i + 1, src_path))
        out.append(src[offsets[i]:end_idx])
        out.append('')
        got.append(m.group(1))
    open(out_path, 'w', encoding='utf-8').write('\n'.join(out) + '\n')
    sys.stderr.write('extracted %d functions: %s\n' % (len(got), ' '.join(got)))


if __name__ == '__main__':
    main()
