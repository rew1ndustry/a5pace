#!/bin/bash
# a5tick must stay a thing that could be put in an FPGA: whole numbers only, and nothing asked of anybody else. it is compiled
# with the floating point registers forbidden, and may call nothing but the copying and clearing of memory.
cd "$(dirname "$0")/.." || exit 1
CC=${CC:-cc}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags="-O2 -fno-stack-protector -U_FORTIFY_SOURCE -Iinclude"

# the check itself is tried first: this must be refused, or the compiler cannot say
echo 'double f( double x ) { return x * 2; }' > "$work/float.c"
if echo 'int f( int x ) { return x; }' | $CC -mgeneral-regs-only -x c -c -o "$work/x.o" - 2> /dev/null &&
   ! $CC -O2 -mgeneral-regs-only -c -o "$work/x.o" "$work/float.c" 2> /dev/null; then
  if ! $CC $flags -mgeneral-regs-only -c -o "$work/a5tick.o" src/a5tick.c; then
    echo "FAIL a5tick.c uses floating point"
    exit 1
  fi
  said="no floating point"
else
  said="floating point not checked: this compiler cannot"
fi

$CC $flags -c -o "$work/a5tick.o" src/a5tick.c || exit 1
other=$(nm -u "$work/a5tick.o" | awk '{ print $NF }' | grep -v -x -e memcpy -e memset -e memmove -e '__aeabi_.*')
if [ -n "$other" ]; then
  echo "FAIL a5tick.c calls:" $other
  exit 1
fi

echo "a5tick stands alone: $said, no calls out"
