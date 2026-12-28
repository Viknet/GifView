"""Sample files for the UI checks on all systems."""
import os, time


def gif(width, height, frames, delay_cs):
    """A GIF of solid frames, uncompressed: a clear code precedes each pixel."""
    out = b"GIF89a" + width.to_bytes(2, "little") + height.to_bytes(2, "little") + b"\x81\0\0"
    out += bytes([200, 60, 60, 60, 160, 60, 60, 90, 200, 230, 200, 60])
    for i in range(frames):
        # Codes are 3 bits: clear (4), color. 8 codes fill 3 bytes.
        group = sum((4 | (i % 4) << 3) << (6 * n) for n in range(4)).to_bytes(3, "little")
        data = group * (width * height // 4)
        out += b"\x21\xf9\x04\x04" + delay_cs.to_bytes(2, "little") + b"\0\0"
        out += b"\x2c\0\0\0\0" + width.to_bytes(2, "little") + height.to_bytes(2, "little") + b"\0\x02"
        for at in range(0, len(data), 255):
            chunk = data[at:at + 255]
            out += bytes([len(chunk)]) + chunk
        out += b"\0"
    return out + b"\x3b"


def write_files(folder, pause):
    # In the order of being added. The creation year follows; an earlier
    # modification time also moves the creation time back.
    for name, data, year in [
        ("10.gif", gif(100, 80, 2, 50), 2021),
        ("B.GIF", gif(60, 40, 5, 10), 2024),
        ("2.gif", gif(40, 30, 1, 10), 2022),
        ("1.gif", gif(120, 90, 10, 5), 2023),
    ]:
        path = os.path.join(folder, name)
        with open(path, "wb") as f:
            f.write(data)
        stamp = time.mktime((year, 1, 1, 0, 0, 0, 0, 0, -1))
        os.utime(path, (stamp, stamp))
        time.sleep(pause)
    for name in ("3.gif", "notes.txt"):
        with open(os.path.join(folder, name), "w") as f:
            f.write("not an image")
