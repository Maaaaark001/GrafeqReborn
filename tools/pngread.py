"""Minimal PNG reader for the regression checks (stdlib only).

The exported images are 8-bit RGB or RGBA with no interlacing.  Keeping the
decoder here means the tests need no imaging package: a clean machine with
Python and the built binaries can run the whole CTest suite.
"""
import struct
import zlib


def read_png(path):
    """Return (width, height, channels, rows); rows are bytearrays."""
    with open(path, 'rb') as f:
        data = f.read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG: ' + str(path))
    pos = 8
    idat = b''
    width = height = color_type = None
    while pos < len(data):
        length, ctype = struct.unpack('>I4s', data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b'IHDR':
            width, height, bit_depth, color_type, _, _, interlace = \
                struct.unpack('>IIBBBBB', chunk)
            if bit_depth != 8 or interlace != 0 or color_type not in (2, 6):
                raise ValueError('unsupported PNG format')
        elif ctype == b'IDAT':
            idat += chunk
        elif ctype == b'IEND':
            break
    raw = zlib.decompress(idat)
    channels = 3 if color_type == 2 else 4
    stride = width * channels
    rows = []
    prev = bytearray(stride)
    i = 0
    for _ in range(height):
        filt = raw[i]
        i += 1
        line = bytearray(raw[i:i + stride])
        i += stride
        if filt == 1:
            for x in range(channels, stride):
                line[x] = (line[x] + line[x - channels]) & 0xFF
        elif filt == 2:
            for x in range(stride):
                line[x] = (line[x] + prev[x]) & 0xFF
        elif filt == 3:
            for x in range(stride):
                a = line[x - channels] if x >= channels else 0
                line[x] = (line[x] + ((a + prev[x]) >> 1)) & 0xFF
        elif filt == 4:
            for x in range(stride):
                a = line[x - channels] if x >= channels else 0
                b = prev[x]
                c = prev[x - channels] if x >= channels else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 0xFF
        rows.append(line)
        prev = line
    return width, height, channels, rows


def rgb_rows(path):
    """Return (width, height, rows) with three bytes per pixel."""
    width, height, channels, rows = read_png(path)
    if channels == 3:
        return width, height, rows
    out = []
    for row in rows:
        rgb = bytearray(width * 3)
        for x in range(width):
            rgb[x * 3:x * 3 + 3] = row[x * 4:x * 4 + 3]
        out.append(rgb)
    return width, height, out
