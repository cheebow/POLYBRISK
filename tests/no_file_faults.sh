#!/usr/bin/env bash
# プラグインのバイナリー (と polybrisk_render、polybrisk_qa) に、ファイルの書き込みの注入口がないこと: Kit のもの
# (CHEEBOW_AUDIO_FILE_FAULTS) も POLYBRISK のもの (POLYBRISK_FILE_FAULTS) も。CTest polybrisk_no_file_faults。
#   - 対照: 注入口を持つテストのプログラムに、印が 2 つともある
#   - どのバイナリーにも Kit の SafeFile がある (見るファイルを間違えていない) が、印はない
#   no_file_faults.sh <注入口つきのテストのプログラム> <バイナリー>...
set -uo pipefail
FAULTY="$1"; shift
MARKERS=('.cheebow-file-faults-collision.tmp' 'polybrisk-file-faults-built-in')
PRESENT='the temporary file could not be created in'
FAILED=0
has() { LC_ALL=C grep -aqF -- "$2" "$1"; }
for m in "${MARKERS[@]}"; do
    if has "$FAULTY" "$m"; then echo "ok: the test program has the marker $m (control)"; else echo "FAIL: no marker $m in $FAULTY - this check sees nothing"; FAILED=1; fi
done
for binary in "$@"; do
    [ -f "$binary" ] || { echo "FAIL: no binary $binary"; FAILED=1; continue; }
    if ! has "$binary" "$PRESENT"; then echo "FAIL: $(basename "$binary") does not contain the Kit's SafeFile - this check sees nothing"; FAILED=1; continue; fi
    found=0
    for m in "${MARKERS[@]}"; do has "$binary" "$m" && { echo "FAIL: $(basename "$binary") contains the test hooks ($m)"; found=1; }; done
    [ $found -eq 0 ] && echo "ok: $(basename "$binary") has the Kit's SafeFile without test hooks" || FAILED=1
done
exit $FAILED
