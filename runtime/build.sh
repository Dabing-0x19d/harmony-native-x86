#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p ../build/o
F="-ffreestanding -fno-stack-protector -fno-exceptions -fno-rtti -fno-threadsafe-statics -fpie -fno-strict-aliasing -fno-asynchronous-unwind-tables -mno-red-zone -mgeneral-regs-only -O2 -std=c++20 -Wall -Wno-unused-parameter -Wno-unused-function -Wno-parentheses -Wno-misleading-indentation"
for f in main sys filter dev arena binder net; do
    g++ $F -c "${f}.cc" -o "../build/o/${f}.o" &
done
gcc -fpie -c entry.S -o ../build/o/entry.o
wait
ld -static -nostdlib -Ttext-segment=0x2000000000 -z max-page-size=4096 -z separate-code \
   -o ../build/msh \
   ../build/o/entry.o ../build/o/main.o ../build/o/sys.o ../build/o/filter.o ../build/o/dev.o ../build/o/arena.o ../build/o/binder.o ../build/o/net.o
ls -lh ../build/msh
readelf -l ../build/msh | grep -E "LOAD|Entry"
