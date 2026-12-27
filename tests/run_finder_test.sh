#!/bin/sh
# Builds the made-up game at the known build's addresses and at others, and runs the finder on both.
# Usage: run_finder_test.sh <scripthook-vi-ps5 checkout>
set -e
here=$(cd "$(dirname "$0")" && pwd); S="$1/platforms/ps5"; w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
clang -target x86_64-unknown-linux-gnu -O2 -ffreestanding -fno-omit-frame-pointer -fpie -ffunction-sections -fdata-sections \
  -fcf-protection=none -c "$here/finder_fake.c" -o "$w/fake.o"
link() { sed "s/NAT_OWNED/$2/; s/NAT_LOTS/$3/" "$here/finder_fake.ld" > "$w/$1.ld"; ld.lld -static -e register_callbacks -T "$w/$1.ld" "$w/fake.o" -o "$w/$1.elf"; }
link known 0x6CB8AD0 0x6CB89F0
link moved 0x6D10040 0x6D00010
gcc -O2 -g -fsanitize=address,undefined -Wall -Wextra -I"$here/../finder" -I"$S/payload" -I"$S/runtime" "$here/finder_test.c" \
  "$here/../finder/find_estate.c" "$S/payload/scan.c" "$S/payload/resolve.c" "$S/payload/profile.c" "$S/runtime/native_call.c" -o "$w/t"
"$w/t" "$w/known.elf" "$w/moved.elf"
