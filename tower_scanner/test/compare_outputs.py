#!/usr/bin/env python3
"""Checks that two dumps from compare_dump agree: same lines, numbers within a relative 1e-3
(the scanner's tables are rounded to float, the reference builds them at start-up)."""
import re
import sys

def load(path):
    return open(path).read().splitlines()

def numbers(line):
    return [float(x) for x in re.findall(r"-?\d+\.?\d*(?:e[-+]?\d+)?", line)]

def main(a, b):
    la, lb = load(a), load(b)
    if len(la) != len(lb):
        print(f"line count differs: {len(la)} vs {len(lb)}")
        return 1
    worst = 0.0
    for i, (x, y) in enumerate(zip(la, lb)):
        nx, ny = numbers(x), numbers(y)
        if len(nx) != len(ny):
            print(f"line {i}: different shape\n  {x}\n  {y}")
            return 1
        for p, q in zip(nx, ny):
            err = abs(p - q) / max(1.0, abs(p), abs(q))
            worst = max(worst, err)
            if err > 1e-3:
                print(f"line {i}: {p} vs {q}\n  {x}\n  {y}")
                return 1
    print(f"{len(la)} lines agree, worst relative difference {worst:.2e}")
    return 0

if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))
