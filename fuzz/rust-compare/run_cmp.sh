#!/usr/bin/env bash
# run_cmp.sh FIRST LAST : Lanner native vs oracle vs rustc acceptance, output agreement, sanitizers
cd /home/claude/hammer/rustcmp; export PATH=/home/claude/hammer/bin17:$PATH LANNER_CLANG=/usr/bin/clang-18
ORA=/home/claude/hammer/oracle-fix
for i in $(seq $1 $2); do c=$(printf "c%03d" $i)
  timeout 60 lanner cases/$c.lan --check >/dev/null 2>&1; n=$?
  timeout 60 $ORA cases/$c.lan --check >/dev/null 2>&1; o=$?
  rustc --edition 2021 -o /tmp/rs_$c cases/$c.rs >/tmp/rs_$c.log 2>&1; r=$?
  na=$([ $n -eq 0 ] && echo A || echo R); oa=$([ $o -eq 0 ] && echo A || echo R); ra=$([ $r -eq 0 ] && echo A || echo R)
  san=-; same=-
  if [ "$na" == "A" ] && [ "$oa" == "A" ] && [ "$ra" == "A" ]; then
    timeout 60 /tmp/rs_$c >/tmp/rs_$c.out 2>&1
    timeout 60 lanner cases/$c.lan --run >/tmp/ln_$c.out 2>/dev/null </dev/null
    [ "$(tr -d '\r' </tmp/rs_$c.out)" == "$(tr -d '\r' </tmp/ln_$c.out)" ] && same=SAME || same=DIFF
  fi
  if [ "$na" == "A" ]; then
    LANNER_CLANG=/home/claude/hammer/asan/clang timeout 120 lanner cases/$c.lan -o /tmp/asan_$c >/dev/null 2>&1
    if [ -x /tmp/asan_$c ]; then timeout 60 /tmp/asan_$c >/tmp/asan_$c.out 2>&1; grep -qE "AddressSanitizer|runtime error" /tmp/asan_$c.out && san=HIT || san=clean; else san=BUILD_FAIL; fi
  fi
  echo -e "$c\tlanner=$na\toracle=$oa\trust=$ra\tout=$same\tsan=$san" >> results.tsv
done
echo CHUNK_DONE $1 $2 >> results.tsv
