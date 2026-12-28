#!/bin/bash
# The full gate before a commit that can change generated code. Its parts
# write to separate directories and run side by side, JOBS at a time
# (default 24). Set the environment of tests/run.py first; SLOTS_JSON is
# vspa-tools' encoding/vspa2_insns.json, LLVM_SRC the patched llvm-project.
# Name SLOTS_JSON inside vspa-tools/encoding, not a copy elsewhere: the slots
# test imports lex.py from the folder the file lies in. LLVM_BUILD needs lib/
# and include/ as well as bin/, because the slots test compiles against them.
# If either is missing, slots fails without having compared anything.
# Do not rebuild clang while it runs, and run one gate at a time.
#   scripts/gate.sh > gate.log 2>&1; grep -v '^PASS' gate.log
# Good: N/N passed at four levels, 0 errors, 0 disagreements, every rand_au
# line with 'differ': 0 and 'trap': 0, every rand_loops and rand_bytes line with 'differ': 0
# and 'error': 0, nothing after INTRIN and before SHAPES
# that says FAIL, and no benchmark slower than README.md without a reason.
# The last line counts the parts whose exit code was not 0.
cd "$(dirname "$0")/.." || exit 1
: "${LLVM_BUILD:?}" "${VSPA_AS:?}" "${ISS_PY:?}" "${VSPA_CHECK:?}" "${SLOTS_JSON:?}" "${LLVM_SRC:?}"
export SLOTS_JSON LLVM_SRC
rm -rf tests/build/rand_au tests/build/rand_loops tests/build/rand_bytes
L=$(mktemp -d)
export L
part() { # NAME ARGS...: output to $L/NAME, a file NAME.bad on failure
  n=$1; shift
  nice python3 -I "$@" > "$L/$n" 2>&1 || { echo "exit code not 0: $n" > "$L/$n.bad"; }
}
export -f part
{
  for o in O0 O1 O2 Os; do echo "part run.$o tests/run.py -$o"; done
  echo "part bench tests/bench.py"
  echo "part intrin tests/intrin.py"
  echo "part slots tests/slots.py $SLOTS_JSON"
  # 480 cases per seed, in four parts
  for s in 101 102 103 104 105 106 107 108; do
    g=""; [ $((s % 2)) = 0 ] && g="-mllvm -vspa-modulo-gain=0"
    for i in 0 120 240 360; do
      echo "part rand.$s.$i tests/rand_au.py --seed $s --start $i --n 120 -- $g"
    done
  done
  # scalar loops: 40 programs of 40 loops
  for i in 0 5 10 15 20 25 30 35; do echo "part loops.$i tests/rand_loops.py --seed 1 --start $i --n 5"; done
  for i in 0 10 20 30; do echo "part bytes.$i tests/rand_bytes.py --seed 1 --start $i --n 10"; done
} | xargs -P "${JOBS:-24}" -I{} bash -c '{}'
for o in O0 O1 O2 Os; do cat "$L/run.$o"; done
tail -3 "$L/slots"
grep -v PASS "$L/intrin"
echo INTRIN DONE
grep -h "rand_au:\|differs\|ERROR" "$L"/rand.*[0-9]
python3 -I - "$L" <<'P'
import ast, glob, sys
t = {}
for f in glob.glob(sys.argv[1] + "/rand.*[0-9]"):
    for x in open(f):
        if x.startswith("rand_au: {"):
            for k, v in ast.literal_eval(x[9:]).items():
                t[k] = t.get(k, 0) + v
print("rand_au total:", t, "of", 8 * 480)
P
grep -h "rand_loops:\|differs\|ERROR" "$L"/loops.*[0-9]
grep -h "rand_bytes:\|differs\|ERROR" "$L"/bytes.*[0-9]
grep "^|\|ERROR\|WRONG" "$L/bench"
find tests/build -name "*.sx" -not -path "*/packed/*" -print0 | xargs -0 -P 8 -n 100 python3 -I tests/shapes.py
echo SHAPES DONE
cat "$L"/*.bad 2> /dev/null
bad=$(find "$L" -name '*.bad' | wc -l)
echo "GATE DONE, parts failed: $bad"
rm -r "$L"
[ "$bad" = 0 ]
