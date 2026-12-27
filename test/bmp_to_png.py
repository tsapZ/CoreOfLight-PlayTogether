"""bmp_to_png.py <in.bmp> <out.png> [step]: a 24-bit BMP (coop_probe --snap) as a PNG, every <step>th pixel (default 2),
to look at. Stdlib only."""
import struct
import sys
import zlib


def main():
    src, dst = sys.argv[1], sys.argv[2]
    step = int(sys.argv[3]) if len(sys.argv) > 3 else 2
    data = open(src, "rb").read()
    w, h = struct.unpack("<ii", data[18:26])
    stride = (w * 3 + 3) & ~3
    pixels = data[54:]
    rows = []
    for y in range(0, h, step):
        src_row = pixels[(h - 1 - y) * stride:(h - 1 - y) * stride + w * 3]
        line = bytearray()
        for x in range(0, w, step):
            b, g, r = src_row[x * 3:x * 3 + 3]
            line += bytes([r, g, b])
        rows.append(b"\x00" + bytes(line))
    width, height = (w + step - 1) // step, (h + step - 1) // step

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))
    open(dst, "wb").write(png)
    print(dst, width, height)


if __name__ == "__main__":
    main()
