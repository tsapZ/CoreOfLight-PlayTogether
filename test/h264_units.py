"""h264_units.py <file.h264> [first] [last]: the access units of an Annex B file (split before each AUD) with their NAL
unit types and sizes, and for slices first_mb, slice_type and frame_num (from the slice header; the SPS's
log2_max_frame_num is assumed 4 + 0, as both encoders here write). For finding which frames a decoder holds back
(decode_lag). Stdlib only."""
import sys

sys.path.insert(0, __import__("os").path.dirname(__file__))
from h264_sps import Bits, nal_units  # noqa: E402

NAMES = {1: "P/B", 5: "IDR", 6: "SEI", 7: "SPS", 8: "PPS", 9: "AUD", 12: "filler"}


def slice_info(nal):
    b = Bits(nal[1:16])
    first_mb = b.ue()
    slice_type = b.ue()
    b.ue()  # pps id
    frame_num = b.u(4)
    return "mb%d t%d fn%d" % (first_mb, slice_type, frame_num)


def main():
    data = open(sys.argv[1], "rb").read()
    first = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    last = int(sys.argv[3]) if len(sys.argv) > 3 else 20
    au, aus = [], []
    for nal in nal_units(data):
        if nal and (nal[0] & 0x1F) == 9 and au:
            aus.append(au)
            au = []
        au.append(nal)
    if au:
        aus.append(au)
    for i, units in enumerate(aus[first:last + 1], first):
        parts = []
        for nal in units:
            t = nal[0] & 0x1F
            text = "%s %d" % (NAMES.get(t, str(t)), len(nal))
            if t in (1, 5):
                text += " (" + slice_info(nal) + ")"
            if t == 6:
                text += " (payload %d)" % nal[1]
            parts.append(text)
        print("AU %d: %s" % (i, ", ".join(parts)))


if __name__ == "__main__":
    main()
