#!/bin/bash
# lays C files out to the rules in .clang-format, and proves that nothing but the layout changed: every C file of the
# project is compiled before and after, and the object code must be identical. if it is not, the files are put back.
# clang-format only does the mechanical part. a short comment above each function, and blank lines between the blocks
# inside one, are still to be added by hand; run this again afterwards for the proof.
#   tools/layout.sh FILE...       lay out and prove
#   tools/layout.sh --prove REV   prove the working files against a commit (after editing by hand)
# clang-format 23.1.8 is needed: on the PATH, or named by CLANG_FORMAT. to get it, outside the repository:
#   python3 -m venv ~/.cache/a5layout && ~/.cache/a5layout/bin/pip install clang-format==23.1.8
cd "$(dirname "$0")/.." || exit 1
root=$PWD
FMT=${CLANG_FORMAT:-$(command -v clang-format || echo "$HOME/.cache/a5layout/bin/clang-format")}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# compile every C file under the folder $1 into $2. __LINE__ is held still, or a moved line would count as a change
objects() {
  mkdir -p "$2"
  export OUT=$2 ROOT=$root
  export FLACINC=${FLACDIR:-$HOME/arb/flac}/include
  ( cd "$1" && ls src/*.c tools/*.c tests/*.c examples/*.c | xargs -P 6 -I{} sh -c '
    cc -O2 -w -D__LINE__=0 -Wno-builtin-macro-redefined -Iinclude -Isrc -I"$ROOT/third_party/sqlite" -I"$FLACINC" \
      $(pkg-config --cflags sdl2 2> /dev/null) -c -o "$OUT/$(echo {} | tr / _).o" {} 2> /dev/null || echo {} >> "$OUT/not_compiled"' )
}

# compare the two sets of objects
prove() {
  if ! diff -r "$work/before" "$work/after"; then
    echo "layout: the compiled code is NOT the same"
    return 1
  fi
  echo "layout: $(ls "$work/after"/*.o | wc -l) files compile to the same code as before"
  [ -f "$work/after/not_compiled" ] && echo "layout: not compiled, so not proved: $(sort "$work/after/not_compiled" | tr '\n' ' ')"
  return 0
}

[ -f src/schema_sql.h ] || make -s src/schema_sql.h

if [ "$1" = --prove ]; then
  mkdir "$work/old"
  git archive "${2:?which commit?}" | tar -x -C "$work/old"
  cp src/schema_sql.h "$work/old/src/"
  objects "$work/old" "$work/before"
  objects "$root" "$work/after"
  prove
  exit
fi

[ $# -gt 0 ] || { sed -n '2,10s/^# \{0,1\}//p' "$0"; exit 2; }
"$FMT" --version > /dev/null 2>&1 || { echo "layout: no clang-format (see the top of $0)"; exit 1; }
objects "$root" "$work/before"
mkdir "$work/keep"
for f in "$@"; do
  cp "$f" "$work/keep/$(echo "$f" | tr / _)"
  "$FMT" -i "$f"
done
objects "$root" "$work/after"
if ! prove; then
  for f in "$@"; do cp "$work/keep/$(echo "$f" | tr / _)" "$f"; done
  echo "layout: the files were put back"
  exit 1
fi
awk 'length > 120 { print FILENAME ":" FNR ": still " length " characters" }' "$@"
