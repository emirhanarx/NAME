def fib_iter(n):
    a, b = 0, 1
    i = 0
    while i < n:
        a, b = b, a + b
        i += 1
    return a
r = 0
for _ in range(5000):
    r = fib_iter(90)
print(r)
