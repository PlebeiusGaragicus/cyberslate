# touch.txt (the Basic's touch recorder) → a kinput ring log on the 758×1024 design canvas, timed by X's event time
import sys
k = 758 / 1072
for line in open(sys.argv[1]):
    f = line.split()
    if len(f) < 9 or f[1] != "in" or f[3] not in ("down", "move", "up"):
        continue
    print(f"{int(f[8]) / 1000:.3f} 0 0 0")
    print(f"> {f[3]} {round(int(f[4]) * k)} {round(int(f[5]) * k)}")
