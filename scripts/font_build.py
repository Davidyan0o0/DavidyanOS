"""Build a small, sorted Unicode bitmap table, not a copy of a font file."""

import os
import struct
import subprocess


def _gb2312():
    return ''.join(bytes((lead, trail)).decode('gb2312', 'ignore')
                   for lead in range(0xa1, 0xf8) for trail in range(0xa1, 0xff))


def _windows_glyphs():
    """Draw the installed Simplified Chinese face into a 16x16 monochrome DIB."""
    import ctypes as c

    gdi = c.WinDLL('gdi32')
    # GDI handles are pointer-sized even on a 64-bit build host.
    for name in ('CreateCompatibleDC', 'CreateDIBSection', 'CreateFontW', 'SelectObject'):
        getattr(gdi, name).restype = c.c_void_p
    dc = c.c_void_p(gdi.CreateCompatibleDC(None))
    if not dc:
        return {}
    bitmap = font = None
    try:
        # Negative height: top-down. One DWORD per scanline, MSB first.
        info = struct.pack('<IiiHHIIiiIIII', 40, 16, -16, 1, 1, 0, 0, 0, 0, 2, 0,
                           0, 0xffffff)
        bits = c.c_void_p()
        bitmap = c.c_void_p(gdi.CreateDIBSection(dc, info, 0, c.byref(bits), None, 0))
        if not bitmap or not gdi.SelectObject(dc, bitmap):
            return {}
        # GB2312_CHARSET and NONANTIALIASED_QUALITY. The font mapper can
        # substitute an installed Chinese face if SimSun is not present.
        font = c.c_void_p(gdi.CreateFontW(16, 0, 0, 0, 400, 0, 0, 0, 134,
                                         0, 0, 3, 0, 'SimSun'))
        if not font or not gdi.SelectObject(dc, font):
            return {}
        chars = _gb2312()
        indices = (c.c_ushort * len(chars))()
        # GGI_MARK_NONEXISTING_GLYPHS prevents thousands of identical boxes
        # on Windows installations without a suitable language pack.
        if gdi.GetGlyphIndicesW(dc, chars, len(chars), indices, 1) != len(chars):
            return {}
        if sum(i not in (0, 0xffff) for i in indices) < 3000:
            return {}
        gdi.SetTextColor(dc, 0xffffff)
        gdi.SetBkColor(dc, 0)
        rect = (c.c_long * 4)(0, 0, 16, 16)
        glyphs = {}
        for char, index in zip(chars, indices):
            if index in (0, 0xffff):
                continue
            # ETO_OPAQUE | ETO_CLIPPED clears even a half-width glyph's cell.
            if not gdi.ExtTextOutW(dc, 0, 0, 6, rect, char, 1, None):
                continue
            gdi.GdiFlush()
            rows = struct.unpack('>' + 'Hxx' * 16, c.string_at(bits, 64))
            if any(rows) or char == '\u3000':
                glyphs[ord(char)] = rows
        return glyphs
    finally:
        gdi.DeleteDC(dc)
        if font:
            gdi.DeleteObject(font)
        if bitmap:
            gdi.DeleteObject(bitmap)


def _ui_glyphs(source):
    """Original 16x16 UI strokes. Each hex pair is an (x,y) point."""
    glyphs = {}
    for line in source.read_text(encoding='utf-8').splitlines():
        if not line or line.startswith('#'):
            continue
        char, *strokes = line.split()
        rows = [0] * 16
        for stroke in strokes:
            points = bytes.fromhex(stroke)
            x, y = divmod(points[0], 16)
            rows[y] |= 0x8000 >> x
            for point in points[1:]:
                u, v = divmod(point, 16)
                steps = max(abs(u - x), abs(v - y))
                for i in range(1, steps + 1):
                    px = x + round(i * (u - x) / steps)
                    py = y + round(i * (v - y) / steps)
                    rows[py] |= 0x8000 >> px
                x, y = u, v
        glyphs[ord(char)] = rows
    return glyphs


def build_font(root, out):
    glyphs = _ui_glyphs(root / 'drivers/video/ui.strokes')
    if os.name == 'nt':
        try:
            glyphs.update(_windows_glyphs())
        except OSError as error:
            print(f'GDI unavailable: {error}')
    if len(glyphs) < 3000:
        print('No installed GB2312 font available; using the built-in UI subset.')
    # uint16_t count; sorted {uint16_t codepoint, rows[16];} records.
    data = bytearray(struct.pack('<H', len(glyphs)))
    for code, rows in sorted(glyphs.items()):
        data.extend(struct.pack('<17H', code, *rows))
    out.mkdir(parents=True, exist_ok=True)
    (out / 'video_font.bin').write_bytes(data)
    subprocess.run(['i686-elf-objcopy', '-I', 'binary', '-O', 'elf32-i386',
                    '-B', 'i386', '--rename-section',
                    '.data=.rodata,alloc,load,readonly,data,contents',
                    'video_font.bin', 'video_font.o'], cwd=out, check=True)
    print(f'Video font: {len(glyphs)} glyphs ({len(data)} bytes)')
    return [out / 'video_font.o']
