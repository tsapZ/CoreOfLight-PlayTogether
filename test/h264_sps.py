"""h264_sps.py <file.h264>: the NAL units of an Annex B file (coop_probe --dump) and what its SPS says about frame
order: profile, level, pic_order_cnt_type, max_num_ref_frames, and the VUI's bitstream_restriction
(max_num_reorder_frames, max_dec_frame_buffering). A decoder that is not told "no reordering" may hold frames back.
Stdlib only."""
import sys


class Bits:
    def __init__(self, data):
        # Emulation prevention bytes (00 00 03) out first.
        out = bytearray()
        zeros = 0
        for b in data:
            if zeros >= 2 and b == 3:
                zeros = 0
                continue
            out.append(b)
            zeros = zeros + 1 if b == 0 else 0
        self.data = bytes(out)
        self.pos = 0

    def u(self, n):
        v = 0
        for _ in range(n):
            byte = self.data[self.pos >> 3]
            v = (v << 1) | ((byte >> (7 - (self.pos & 7))) & 1)
            self.pos += 1
        return v

    def ue(self):
        zeros = 0
        while self.u(1) == 0:
            zeros += 1
        return (1 << zeros) - 1 + (self.u(zeros) if zeros else 0)

    def se(self):
        k = self.ue()
        return (k + 1) // 2 if k & 1 else -(k // 2)


def nal_units(data):
    i, n = 0, len(data)
    starts = []
    while i + 3 <= n:
        if data[i] == 0 and data[i + 1] == 0 and data[i + 2] == 1:
            starts.append(i + 3)
            i += 3
        else:
            i += 1
    for k, s in enumerate(starts):
        end = starts[k + 1] - 3 if k + 1 < len(starts) else n
        while end > s and data[end - 1] == 0:
            end -= 1
        yield data[s:end]


def scaling_list(b, size):
    last, nxt = 8, 8
    for _ in range(size):
        if nxt:
            nxt = (last + b.se() + 256) % 256
        last = nxt or last


def sps(nal):
    b = Bits(nal[1:])
    profile = b.u(8)
    b.u(8)
    level = b.u(8)
    b.ue()
    info = {"profile_idc": profile, "level_idc": level}
    if profile in (100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135):
        chroma = b.ue()
        if chroma == 3:
            b.u(1)
        b.ue()
        b.ue()
        b.u(1)
        if b.u(1):
            for i in range(8 if chroma != 3 else 12):
                if b.u(1):
                    scaling_list(b, 16 if i < 6 else 64)
    b.ue()  # log2_max_frame_num_minus4
    poc_type = b.ue()
    info["pic_order_cnt_type"] = poc_type
    if poc_type == 0:
        b.ue()
    elif poc_type == 1:
        b.u(1)
        b.se()
        b.se()
        for _ in range(b.ue()):
            b.se()
    info["max_num_ref_frames"] = b.ue()
    b.u(1)
    w = (b.ue() + 1) * 16
    h_units = b.ue() + 1
    frame_mbs_only = b.u(1)
    info["coded_size"] = "%dx%d" % (w, h_units * 16 * (2 - frame_mbs_only))
    if not frame_mbs_only:
        b.u(1)
    b.u(1)
    if b.u(1):
        info["crop"] = [b.ue() for _ in range(4)]
    vui = b.u(1)
    info["vui"] = bool(vui)
    if vui:
        if b.u(1):  # aspect_ratio_info
            if b.u(8) == 255:
                b.u(16)
                b.u(16)
        if b.u(1):
            b.u(1)
        if b.u(1):  # video_signal_type
            b.u(3)
            b.u(1)
            if b.u(1):
                b.u(8)
                b.u(8)
                b.u(8)
        if b.u(1):
            b.ue()
            b.ue()
        if b.u(1):  # timing_info
            b.u(32)
            b.u(32)
            b.u(1)
        for _ in range(2):  # nal_hrd, vcl_hrd
            if b.u(1):
                cnt = b.ue() + 1
                b.u(4)
                b.u(4)
                for _ in range(cnt):
                    b.ue()
                    b.ue()
                    b.u(1)
                b.u(5)
                b.u(5)
                b.u(5)
                b.u(5)
        # (low_delay_hrd_flag is only there with an HRD; the flags above say whether.)
        info["note"] = "VUI parse is approximate after the HRD"
        b.u(1)  # pic_struct_present
        if b.u(1):
            b.u(1)
            b.ue()
            b.ue()
            b.ue()
            b.ue()
            info["max_num_reorder_frames"] = b.ue()
            info["max_dec_frame_buffering"] = b.ue()
        else:
            info["bitstream_restriction"] = False
    return info


def main():
    data = open(sys.argv[1], "rb").read()
    names = {1: "slice", 5: "IDR slice", 6: "SEI", 7: "SPS", 8: "PPS", 9: "AUD"}
    for nal in nal_units(data):
        t = nal[0] & 0x1F
        print("NAL %d %s, %d bytes" % (t, names.get(t, "?"), len(nal)))
        if t == 7:
            for k, v in sps(nal).items():
                print("   %s: %s" % (k, v))


if __name__ == "__main__":
    main()
