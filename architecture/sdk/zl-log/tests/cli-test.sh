#!/bin/sh
# cli-test.sh: zl-log send / show (file sink + rotation file ke saath)
B=$(cd "$(dirname "$0")/.." && pwd)/build
F=/tmp/zl-lc.log; rm -f $F $F.1
ZL_LOG_SINK=file:$F $B/zl-log send W "pehli chetavni"
ZL_LOG_SINK=file:$F $B/zl-log send I "sirf jaankari"
ZL_LOG_SINK=file:$F $B/zl-log send E "galti hui"
printf '    5.000000 I purana[1:1] main: rotation wali file\n' > $F.1
fails=0
n=$($B/zl-log show --file $F | wc -l); [ "$n" = 4 ] && echo "PASS cli 1 show: zl.log.1 + zl.log (4 lines)" || { echo "FAIL cli 1 ($n)"; fails=$((fails+1)); }
n=$($B/zl-log show --file $F --level W | wc -l); [ "$n" = 2 ] && echo "PASS cli 2 --level W: sirf E aur W" || { echo "FAIL cli 2 ($n)"; fails=$((fails+1)); }
n=$($B/zl-log show --file $F -n 1 | grep -c "galti hui"); [ "$n" = 1 ] && echo "PASS cli 3 -n 1: aakhri line" || { echo "FAIL cli 3"; fails=$((fails+1)); }
n=$($B/zl-log show --file $F --name purana | wc -l); [ "$n" = 1 ] && echo "PASS cli 4 --name" || { echo "FAIL cli 4 ($n)"; fails=$((fails+1)); }
$B/zl-log show --file $F
rm -f $F $F.1
exit $fails
