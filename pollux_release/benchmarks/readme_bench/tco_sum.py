import sys
sys.setrecursionlimit(2000000)
def sum_(n, acc):
    if n == 0: return acc
    return sum_(n - 1, acc + n)
print(sum_(1000000, 0))
