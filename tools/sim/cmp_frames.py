"""Compare two simulator frame files (e.g. previews.bin before and after a change) label by label.

    python tools/sim/cmp_frames.py old.bin new.bin [label prefix ...]

Prints each label whose frames differ (how many frames, how many pixels at most) and exits 1 if any do.
With prefixes, only labels starting with one of them are compared. A change meant to keep the picture
(tidying, making code work at other sizes) must leave the 32 x 32 output byte for byte the same.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import simfb  # noqa: E402


def main():
    a_path, b_path, *prefixes = sys.argv[1:]
    wa, ha, a = simfb.groups(a_path)
    wb, hb, b = simfb.groups(b_path)
    if (wa, ha) != (wb, hb):
        print(f"different sizes: {wa}x{ha} and {wb}x{hb}")
        return 1
    bad = 0
    for label in list(a) + [k for k in b if k not in a]:
        if prefixes and not label.startswith(tuple(prefixes)):
            continue
        fa, fb = a.get(label), b.get(label)
        if fa is None or fb is None:
            print(f"{label}: only in {'the second' if fa is None else 'the first'} file")
            bad += 1
            continue
        diff = [sum(1 for i in range(0, len(x), 3) if x[i:i + 3] != y[i:i + 3]) for x, y in zip(fa, fb)]
        frames = sum(1 for d in diff if d) + abs(len(fa) - len(fb))
        if frames:
            print(f"{label}: {frames} of {max(len(fa), len(fb))} frames differ, up to {max(diff)} pixels")
            bad += 1
    print(f"{bad} labels differ" if bad else "same")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
