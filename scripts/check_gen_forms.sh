#!/bin/sh
# Regenerate llvm/lib/Target/VSPA/VSPAGenForms.td from a vspa-tools checkout
# and diff it against the committed file.
#   scripts/check_gen_forms.sh VSPA_MODEL_DIR
# Exit 0: same forms (the "Source:" line, naming the tables, may
# differ and is reported). Exit 1: the forms differ; the diff is printed.
# Environment: GEN_TD (default VSPA_MODEL_DIR/encoding/gen_td.py).
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
MODEL=${1:?usage: $0 VSPA_MODEL_DIR}
GEN_TD=${GEN_TD:-$MODEL/encoding/gen_td.py}
TD=$REPO/llvm/lib/Target/VSPA/VSPAGenForms.td
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
python3 -I "$GEN_TD" "$TMP/VSPAGenForms.td" --model "$MODEL" >/dev/null
old=$(grep '^// Source:' "$TD" || true)
new=$(grep '^// Source:' "$TMP/VSPAGenForms.td" || true)
[ "$old" = "$new" ] || echo "note: committed '${old#// }', regenerated '${new#// }'"
if grep -v '^// Source:' "$TD" > "$TMP/a" && grep -v '^// Source:' "$TMP/VSPAGenForms.td" > "$TMP/b" \
   && cmp -s "$TMP/a" "$TMP/b"; then
    echo "VSPAGenForms.td: up to date"
else
    diff -u "$TMP/a" "$TMP/b" | head -100
    echo "VSPAGenForms.td: differs from the generator's output (regenerate and commit)"
    exit 1
fi
