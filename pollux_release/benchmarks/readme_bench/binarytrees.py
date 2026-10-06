class Node:
    __slots__ = ("val", "left", "right")
    def __init__(self, val, left, right):
        self.val = val
        self.left = left
        self.right = right

def make_tree(depth):
    if depth == 0:
        return Node(0, None, None)
    return Node(0, make_tree(depth - 1), make_tree(depth - 1))

def check_tree(node):
    if node.left is None:
        return 1
    return 1 + check_tree(node.left) + check_tree(node.right)

max_depth = 12
min_depth = 4
stretch_depth = max_depth + 1
stretch_tree = make_tree(stretch_depth)
print(check_tree(stretch_tree))

long_lived_tree = make_tree(max_depth)

depth = min_depth
while depth <= max_depth:
    iterations = 1
    d2 = max_depth - depth + min_depth
    while d2 > 0:
        iterations *= 2
        d2 -= 1
    check = 0
    i = 0
    while i < iterations:
        check += check_tree(make_tree(depth))
        i += 1
    print(iterations)
    print(check)
    depth += 2
print(check_tree(long_lived_tree))
