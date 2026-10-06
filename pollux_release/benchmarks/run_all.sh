#!/bin/bash
# Pollux Benchmark Suite — Programming Language Benchmarks adaptation
# Based on https://github.com/hanabi1224/Programming-Language-Benchmarks

POLLUX=${1:-../pollux}
RUNS=${RUNS:-5}

run_bench() {
    local name=$1 file=$2
    local best=999999
    for ((i=0; i<RUNS; i++)); do
        local ms
        ms=$(python3 -c "
import subprocess, time
t0=time.time()
subprocess.run(['$POLLUX','$file'],capture_output=True)
print(int((time.time()-t0)*1000))")
        [ "$ms" -lt "$best" ] && best=$ms
    done
    printf "  %-20s %6dms\n" "$name" "$best"
}

echo ""
echo "╔══════════════════════════════════════════╗"
echo "║  Pollux Benchmark Suite (min of $RUNS runs)  ║"
echo "╚══════════════════════════════════════════╝"
echo ""

run_bench "fib_rec(35)"     "../fib_rec.px"
run_bench "ackermann(3,9)"  "ackermann.px"
run_bench "loop 50M"        "../loop.px"
run_bench "arith 50M"       "../arith.px"
run_bench "call 10M"        "../call.px"
run_bench "levenshtein×20"  "levenshtein.px"
run_bench "nbody 1000"      "nbody.px"
run_bench "quicksort 10K"   "quicksort.px"
run_bench "binarytrees 12"  "binarytrees.px"
run_bench "list 1M"         "../list.px"
run_bench "fib_iter 1M"     "../fib_iter.px"

echo ""
