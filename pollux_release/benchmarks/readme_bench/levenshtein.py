def min3(a, b, c):
    r = a
    if b < r: r = b
    if c < r: r = c
    return r

def levenshtein(s, t):
    sl = len(s)
    tl = len(t)
    d = []
    i = 0
    while i <= sl:
        row = []
        j = 0
        while j <= tl:
            row.append(0)
            j += 1
        d.append(row)
        i += 1
    i = 0
    while i <= sl:
        d[i][0] = i
        i += 1
    j = 0
    while j <= tl:
        d[0][j] = j
        j += 1
    i = 1
    while i <= sl:
        j = 1
        while j <= tl:
            cost = 1
            if s[i-1] == t[j-1]: cost = 0
            d[i][j] = min3(d[i-1][j] + 1, d[i][j-1] + 1, d[i-1][j-1] + cost)
            j += 1
        i += 1
    return d[sl][tl]

a = "abcdefghijklmnopqrstuvwxyz"
b = "zyxwvutsrqponmlkjihgfedcba"
i = 0
while i < 20:
    _ = levenshtein(a, b)
    i += 1
print(levenshtein(a, b))
