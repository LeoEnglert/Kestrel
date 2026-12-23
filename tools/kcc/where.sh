#!/bin/sh
# where.sh WORKDIR CODE_OFFSET: the instruction the verifier names, with its function
w=$1; a=$(($2 + 0x10000))
objdump -d --no-show-raw-insn "$w/prog.elf" --start-address=$((a - 24)) --stop-address=$((a + 8)) | tail -6
nm -n "$w/prog.elf" | awk -v a="$a" '{ v = 0; h = $1; for (i = 1; i <= length(h); i++) v = v * 16 + index("0123456789abcdef", substr(h, i, 1)) - 1; if (v <= a) l = $3 } END { print "in " l }'
