def qsort(lst, lo, hi):
    if lo >= hi: return
    pivot = lst[hi]
    i = lo
    j = lo
    while j < hi:
        if lst[j] <= pivot:
            lst[i], lst[j] = lst[j], lst[i]
            i += 1
        j += 1
    lst[i], lst[hi] = lst[hi], lst[i]
    qsort(lst, lo, i - 1)
    qsort(lst, i + 1, hi)

n = 10000
lst = []
seed = 12345
i = 0
while i < n:
    seed = (seed * 1103515245 + 12345) % 2147483648
    lst.append(seed % 1000000)
    i += 1
qsort(lst, 0, n - 1)
print(lst[0])
print(lst[n - 1])
print(lst[5000])
