#!/bin/sh
# latency-test.sh: poora stack saath chala ke "zl-ctl latency" ka test (PC).
# zl-capd, zl-hwd (boards/sim/hwmap.toml), zl-sensord, zl-audiod, zl-admitd /tmp sockets pe, phir
# zl-ctl latency: har hissa dikhna chahiye, sensors gap ke bina. Exit = FAIL ginti.
# QEMU mein yahi kaam kernel/qemu/init ka section [1i/3] karta hai (asli /run/zl paths).
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
A="$HERE/../.."            # architecture/
T=/tmp/zl-lat-test; rm -rf $T; mkdir -p $T
fails=0
ok()   { echo "PASS $1"; }
bad()  { echo "FAIL $1"; fails=$((fails + 1)); }

for d in services/cap hwd services/sensord services/audio services/admit; do make -s -C "$A/$d" >/dev/null || { echo "build fail: $d"; exit 1; }; done
make -s -C "$HERE" >/dev/null || exit 1

printf 'grant uid=%s node=/hw/mic/0\nverifier uid=%s\n' "$(id -u)" "$(id -u)" > $T/caps.conf
"$A/services/cap/build/zl-capd" --config $T/caps.conf --app-sock $T/cap.sock --verify-sock $T/capv.sock --status $T/caps 2>/dev/null & P1=$!
sleep 0.3
"$A/hwd/build/zl-hwd" --map "$A/boards/sim/hwmap.toml" --sock $T/hw.sock --nodes $T/hw-nodes --cap-verify-sock $T/capv.sock --no-mlock 2>/dev/null & P2=$!
sleep 0.5
"$A/services/sensord/build/zl-sensord" --hw-sock $T/hw.sock --out-sock $T/sensor.sock --status $T/sensord --no-mlock 2>/dev/null & P3=$!
"$A/services/audio/build/zl-audiod" --hw-sock $T/hw.sock --cap-sock $T/cap.sock --out-sock $T/audio.sock --status $T/audio --no-mlock 2>/dev/null & P4=$!
"$A/services/admit/build/zl-admitd" --rt-cpus 2-3 --sock $T/admit.sock --status $T/admit --hwmap "$A/boards/sim/hwmap.toml" 2>/dev/null & P5=$!
sleep 1
ZL_ADMIT_SOCK=$T/admit.sock "$A/services/admit/build/zl-admit" request --name demo --runtime 2000 --period 10000 --hold 4 >/dev/null &
sleep 0.5

ZL_HW_SOCK=$T/hw.sock ZL_HW_NODES=$T/hw-nodes ZL_SENSOR_SOCK=$T/sensor.sock ZL_AUDIO_STATUS=$T/audio ZL_ADMIT_STATUS=$T/admit \
ZL_CTL_SOCK=$T/no-init.sock "$HERE/build/zl-ctl" latency --secs 2 > $T/out.txt 2>&1
rc=$?
cat $T/out.txt

[ $rc = 0 ] && ok "1 zl-ctl latency exit 0" || bad "1 exit $rc"
n=$(grep -cE '^  /hw/(gyro|accel|light|proximity) ' $T/out.txt)
[ "$n" = 4 ] && ok "2 chaaron non-sensitive sensors naape" || bad "2 sensors $n"
grep -q 'sensitive nodes chhode' $T/out.txt && ok "3 mic/gps (token wale) chhode" || bad "3 sensitive"
gy=$(awk '$1=="/hw/gyro"{print $2, $4, $5}' $T/out.txt)
set -- $gy
hz=${1%.*}
[ "${hz:-0}" -ge 990 ] && [ "${hz:-0}" -le 1010 ] && [ "${2:-1}" = 0 ] && ok "4 gyro ~1000 Hz, gap 0" || bad "4 gyro '$gy'"
grep -qE '^  /hw/orientation +(19[0-9]|20[0-9])\.' $T/out.txt && ok "5 fusion /hw/orientation ~200 Hz" || bad "5 fusion"
grep -q 'mic -> speaker latency (us): p50' $T/out.txt && grep -q 'mic chalu' $T/out.txt && ok "6 audio halat (mic chalu)" || bad "6 audio"
grep -q 'contracts: 1' $T/out.txt && grep -qE 'cpu 2 used 0\.200|cpu 3 used 0\.200' $T/out.txt && ok "7 admission: 1 contract, 0.2" || bad "7 admission"
grep -q 'services (zl-init' $T/out.txt && grep -q 'nahi mila' $T/out.txt && ok "8 zl-init nahi: saaf likha, crash nahi" || bad "8 services"

kill $P5 $P4 $P3 $P2 $P1 2>/dev/null; wait 2>/dev/null
[ $fails = 0 ] && echo "PASS: 0 fail" || echo "FAIL: $fails fail"
rm -rf $T
exit $fails
