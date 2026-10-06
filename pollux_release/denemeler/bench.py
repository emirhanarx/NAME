# bench.py
import time
t0 = time.time_ns()
toplam = 0
i = 0
while i < 5000000:
    toplam += i
    i += 1
t1 = time.time_ns()
print(f"Python: {(t1 - t0) / 1_000_000:.1f} ms")
