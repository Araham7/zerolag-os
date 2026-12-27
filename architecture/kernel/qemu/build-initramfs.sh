#!/usr/bin/env bash
# build-initramfs.sh: chhota busybox initramfs, jisme static cyclictest + hackbench + zl-dltest + zl-rtsetup + zl-ring test/bench/control-socket test + zl-capd + zl-hwd/zl-hw + zl-audiod/zl-play + zl-sensord + zl-admitd + zl-logd + zl-trace hain.
# Output: $WORK/initramfs.cpio.gz
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HOME/zl-work}"
SRC="$WORK/src"; BLD="$WORK/bld"; SYSROOT="$BLD/sysroot"; ROOT="$BLD/rootfs"
CC_PREFIX="${CROSS_COMPILE:-aarch64-linux-gnu-}"
JOBS="${JOBS:-$(nproc)}"

BB_VER=1.36.1; RT_VER=2.5; NUMA_VER=2.0.18
BUSYBOX_TAR="${BUSYBOX_TAR:-$SRC/busybox-$BB_VER.tar.bz2}"
RTTESTS_TAR="${RTTESTS_TAR:-$SRC/rt-tests-$RT_VER.tar.gz}"
NUMACTL_TAR="${NUMACTL_TAR:-$SRC/numactl-$NUMA_VER.tar.gz}"

mkdir -p "$SRC" "$BLD"
get() { [ -f "$2" ] || { echo ">> download $1"; curl -fL -o "$2" "$1"; }; }
get "https://busybox.net/downloads/busybox-$BB_VER.tar.bz2" "$BUSYBOX_TAR"
get "https://git.kernel.org/pub/scm/utils/rt-tests/rt-tests.git/snapshot/rt-tests-$RT_VER.tar.gz" "$RTTESTS_TAR"
get "https://github.com/numactl/numactl/archive/refs/tags/v$NUMA_VER.tar.gz" "$NUMACTL_TAR"

cd "$BLD"
rm -rf "busybox-$BB_VER" "rt-tests-$RT_VER" "numactl-$NUMA_VER" "$ROOT"
tar xf "$BUSYBOX_TAR"; tar xf "$RTTESTS_TAR"; tar xf "$NUMACTL_TAR"

# 1) libnuma (static): rt-tests 2.x ko chahiye. Autotools ke bina seedha compile.
echo ">> libnuma.a"
mkdir -p "$SYSROOT/lib" "$SYSROOT/include"
( cd "numactl-$NUMA_VER"
  echo '#define HAVE_ATTRIBUTE_SYMVER 1' > config.h
  for f in libnuma syscall distance affinity sysfs rtnetlink; do
    "${CC_PREFIX}gcc" -O2 -D_GNU_SOURCE -I. -c "$f.c" -o "$f.o"
  done
  "${CC_PREFIX}ar" rcs "$SYSROOT/lib/libnuma.a" libnuma.o syscall.o distance.o affinity.o sysfs.o rtnetlink.o
  cp numa.h numaif.h numacompat1.h "$SYSROOT/include/" )

# 2) cyclictest + hackbench (static)
echo ">> rt-tests $RT_VER"
make -C "rt-tests-$RT_VER" CROSS_COMPILE="$CC_PREFIX" PYLIB= \
  CFLAGS="-O2 -Wall -I$SYSROOT/include" LDFLAGS="-static -L$SYSROOT/lib" cyclictest hackbench

# 3) busybox (static). TC applet band: naye kernel headers ke saath compile nahi hota.
echo ">> busybox $BB_VER"
( cd "busybox-$BB_VER"
  make ARCH=arm64 CROSS_COMPILE="$CC_PREFIX" defconfig >/dev/null
  sed -i 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/; s/^CONFIG_TC=y/# CONFIG_TC is not set/' .config
  make ARCH=arm64 CROSS_COMPILE="$CC_PREFIX" oldconfig </dev/null >/dev/null
  make ARCH=arm64 CROSS_COMPILE="$CC_PREFIX" -j"$JOBS"
  make ARCH=arm64 CROSS_COMPILE="$CC_PREFIX" CONFIG_PREFIX="$ROOT" install >/dev/null )

# 4) rootfs + init
echo ">> rootfs"
mkdir -p "$ROOT"/{proc,sys,dev,tmp,root,usr/bin}
cp "rt-tests-$RT_VER/cyclictest" "rt-tests-$RT_VER/hackbench" "$ROOT/usr/bin/"
# apna SCHED_DEADLINE test (zl.test=dl)
"${CC_PREFIX}gcc" -O2 -Wall -static -pthread -I"$HERE/../../init/zl-init" "$HERE/zl-dltest.c" -o "$ROOT/usr/bin/zl-dltest"
"${CC_PREFIX}gcc" -O2 -Wall -static "$HERE/../../init/rtsetup/zl-rtsetup.c" -o "$ROOT/usr/bin/zl-rtsetup"
"${CC_PREFIX}strip" "$ROOT/usr/bin/cyclictest" "$ROOT/usr/bin/hackbench" "$ROOT/usr/bin/zl-dltest" "$ROOT/usr/bin/zl-rtsetup"
install -m 755 "$HERE/init" "$ROOT/init"
# zl-init (PID 1, C): boot pe rdinit=/sbin/zl-init se chalta hai (run-qemu.sh ZL_INIT=1)
mkdir -p "$ROOT/sbin" "$ROOT/etc/zl/test-services"
cp "$HERE"/test-services/*.toml "$ROOT/etc/zl/test-services/"   # zl.test=svc ke dummy services
"${CC_PREFIX}gcc" -O2 -Wall -static "$HERE/../../init/zl-init/zl-init.c" -o "$ROOT/sbin/zl-init"
ZRING="$HERE/../../ring"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread -I"$HERE/../../hwd/include" -I"$ZRING/include" -I"$ZRING/proto" \
  "$HERE/../../init/zl-ctl/zl-ctl.c" "$HERE/../../init/zl-ctl/latency.c" "$HERE/../../hwd/src/zl_hw.c" \
  "$ZRING/src/zl_ring.c" "$ZRING/src/zl_ring_server.c" "$ZRING/src/zl_ring_client.c" "$ZRING/src/zl_ring_stream.c" "$ZRING/proto/zl_ring_proto.c" \
  -lm -o "$ROOT/usr/bin/zl-ctl"
"${CC_PREFIX}strip" "$ROOT/sbin/zl-init" "$ROOT/usr/bin/zl-ctl"
# zl-ring (architecture/ring/): correctness test aur latency bench
RING="$HERE/../../ring"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$RING/include" "$RING/tests/zl-ring-test.c" "$RING/src/zl_ring.c" -o "$ROOT/usr/bin/zl-ring-test"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$RING/include" "$RING/bench/zl-ring-bench.c" "$RING/src/zl_ring.c" -o "$ROOT/usr/bin/zl-ring-bench"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread -I"$RING/include" -I"$RING/proto" "$RING/tests/zl-ring-ctl-test.c" \
  "$RING/src/zl_ring.c" "$RING/src/zl_ring_server.c" "$RING/src/zl_ring_client.c" "$RING/src/zl_ring_stream.c" "$RING/proto/zl_ring_proto.c" -o "$ROOT/usr/bin/zl-ring-ctl-test"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread -I"$RING/include" -I"$RING/proto" "$RING/tests/zl-ring-crash-test.c" \
  "$RING/src/zl_ring.c" "$RING/src/zl_ring_server.c" "$RING/src/zl_ring_client.c" "$RING/src/zl_ring_stream.c" "$RING/proto/zl_ring_proto.c" -o "$ROOT/usr/bin/zl-ring-crash-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-ring-test" "$ROOT/usr/bin/zl-ring-bench" "$ROOT/usr/bin/zl-ring-ctl-test" "$ROOT/usr/bin/zl-ring-crash-test"
# zl-capd (architecture/services/cap/): ijazat ke tokens
CAP="$HERE/../../services/cap"
RINGSRC="$RING/src/zl_ring.c $RING/src/zl_ring_server.c $RING/src/zl_ring_client.c $RING/src/zl_ring_stream.c $RING/proto/zl_ring_proto.c"
CAPINC="-I$CAP/include -I$RING/include -I$RING/proto"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static $CAPINC "$CAP/zl-capd.c" "$CAP/src/zl_capd.c" "$RING/proto/zl_ring_proto.c" -o "$ROOT/usr/bin/zl-capd"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static $CAPINC "$CAP/zl-cap.c" "$CAP/src/zl_cap.c" "$RING/proto/zl_ring_proto.c" -o "$ROOT/usr/bin/zl-cap"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $CAPINC "$CAP/tests/zl-cap-test.c" "$CAP/src/zl_cap.c" "$CAP/src/zl_capd.c" $RINGSRC -o "$ROOT/usr/bin/zl-cap-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-capd" "$ROOT/usr/bin/zl-cap" "$ROOT/usr/bin/zl-cap-test"
# zl-hwd + zl-hw (architecture/hwd/): /hw tree, sim board ke nakli sensors
HWD="$HERE/../../hwd"
TRACE="$HERE/../../tools/zl-trace"
HWINC="-I$HWD/include -I$TRACE/include $CAPINC"
HWSRC="$HWD/src/zl_hw.c $HWD/src/hwmap.c $HWD/src/gpiod.c $TRACE/src/zl_trace.c"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $HWINC "$HWD/zl-hwd.c" "$HWD/src/zl_hwd.c" $HWSRC "$CAP/src/zl_cap.c" $RINGSRC -lm -o "$ROOT/usr/bin/zl-hwd"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $HWINC "$HWD/zl-hw.c" $HWSRC "$CAP/src/zl_cap.c" $RINGSRC -lm -o "$ROOT/usr/bin/zl-hw"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $HWINC "$HWD/tests/zl-hw-test.c" "$HWD/src/zl_hwd.c" $HWSRC "$CAP/src/zl_cap.c" "$CAP/src/zl_capd.c" $RINGSRC -lm -o "$ROOT/usr/bin/zl-hw-test"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $HWINC "$HWD/tests/zl-gpio-test.c" "$HWD/src/zl_hwd.c" $HWSRC "$CAP/src/zl_cap.c" $RINGSRC -lm -o "$ROOT/usr/bin/zl-gpio-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-hwd" "$ROOT/usr/bin/zl-hw" "$ROOT/usr/bin/zl-hw-test" "$ROOT/usr/bin/zl-gpio-test"
# zl-camd (camera, V4L2 -> dmabuf) + zl-cam CLI + test
CAM="$HERE/../../services/camd"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$CAM/include" $CAPINC "$CAM/zl-camd.c" "$CAM/src/zl_camd.c" "$CAP/src/zl_cap.c" "$RING/proto/zl_ring_proto.c" -o "$ROOT/usr/bin/zl-camd"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$CAM/include" "$CAM/zl-cam.c" "$CAM/src/libzl_cam.c" -o "$ROOT/usr/bin/zl-cam"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$CAM/include" $CAPINC "$CAM/tests/zl-cam-test.c" "$CAM/src/libzl_cam.c" "$CAP/src/zl_cap.c" "$RING/proto/zl_ring_proto.c" -o "$ROOT/usr/bin/zl-cam-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-camd" "$ROOT/usr/bin/zl-cam" "$ROOT/usr/bin/zl-cam-test"
# zl-powerd (RT CPUs ki bijli) + zl-power CLI + test
PWR="$HERE/../../services/power"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$PWR/include" "$PWR/zl-powerd.c" "$PWR/src/zl_powerd.c" -o "$ROOT/usr/bin/zl-powerd"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$PWR/include" "$PWR/zl-power.c" "$PWR/src/zl_powerd.c" -o "$ROOT/usr/bin/zl-power"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$PWR/include" "$PWR/tests/zl-power-test.c" "$PWR/src/zl_powerd.c" -o "$ROOT/usr/bin/zl-power-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-powerd" "$ROOT/usr/bin/zl-power" "$ROOT/usr/bin/zl-power-test"
# zl-netd (network manager) + zl-net CLI + test (veth + apna DHCP server)
NETD="$HERE/../../services/net"; NETSRC="$NETD/src/zl_netd.c $NETD/src/nl.c $NETD/src/nl80211.c $NETD/src/dhcp.c $NETD/src/client.c $NETD/src/wpa.c $NETD/src/wpa_crypto.c"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$NETD/include" "$NETD/zl-netd.c" $NETSRC -o "$ROOT/usr/bin/zl-netd"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$NETD/include" "$NETD/zl-net.c" "$NETD/src/client.c" -o "$ROOT/usr/bin/zl-net"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$NETD/include" "$NETD/tests/zl-net-test.c" $NETSRC -o "$ROOT/usr/bin/zl-net-test"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$NETD/include" "$NETD/tests/zl-wifi-test.c" $NETSRC -o "$ROOT/usr/bin/zl-wifi-test"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$NETD/include" "$NETD/tests/zl-wpa-test.c" "$NETD/src/wpa.c" "$NETD/src/wpa_crypto.c" -o "$ROOT/usr/bin/zl-wpa-test"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$NETD/include" "$NETD/zl-btd.c" "$NETD/src/zl_btd.c" -o "$ROOT/usr/bin/zl-btd"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$NETD/include" "$NETD/zl-bt.c" "$NETD/src/zl_btd.c" -o "$ROOT/usr/bin/zl-bt"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread -I"$NETD/include" "$NETD/tests/zl-bt-test.c" "$NETD/src/zl_btd.c" -o "$ROOT/usr/bin/zl-bt-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-netd" "$ROOT/usr/bin/zl-net" "$ROOT/usr/bin/zl-net-test" "$ROOT/usr/bin/zl-wifi-test" "$ROOT/usr/bin/zl-wpa-test" "$ROOT/usr/bin/zl-btd" "$ROOT/usr/bin/zl-bt" "$ROOT/usr/bin/zl-bt-test"
cp "$HERE/../../boards/sim/hwmap.toml" "$ROOT/etc/zl/hwmap.toml"
# zl-trace (architecture/tools/zl-trace/): kernel ftrace + userspace events, Perfetto JSON
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$TRACE/include" "$TRACE/zl-trace.c" -o "$ROOT/usr/bin/zl-trace"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread -I"$TRACE/include" -I"$RING/include" "$TRACE/tests/zl-trace-test.c" "$TRACE/src/zl_trace.c" "$RING/src/zl_ring.c" -o "$ROOT/usr/bin/zl-trace-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-trace" "$ROOT/usr/bin/zl-trace-test"
# libzl-log + zl-logd + zl-log (architecture/sdk/zl-log/): RT-safe logging
ZLOG="$HERE/../../sdk/zl-log"
LOGINC="-I$ZLOG/include"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static $LOGINC "$ZLOG/zl-logd.c" "$ZLOG/src/zl_logd.c" -o "$ROOT/usr/bin/zl-logd"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $LOGINC -I"$RING/include" "$ZLOG/zl-log.c" "$ZLOG/src/zl_log.c" "$RING/src/zl_ring.c" -o "$ROOT/usr/bin/zl-log"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $LOGINC -I"$RING/include" "$ZLOG/tests/zl-log-test.c" "$ZLOG/src/zl_logd.c" "$ZLOG/src/zl_log.c" "$RING/src/zl_ring.c" -o "$ROOT/usr/bin/zl-log-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-logd" "$ROOT/usr/bin/zl-log" "$ROOT/usr/bin/zl-log-test"
# zl-audiod (architecture/services/audio/): mic + apps -> speaker; RT contract zl-admitd se (libzl-admit)
ADM="$HERE/../../services/admit"
ADMINC="-I$ADM/include"
AUD="$HERE/../../services/audio"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $HWINC $LOGINC -I"$AUD/include" $ADMINC "$AUD/zl-audiod.c" "$AUD/src/zl_audiod.c" "$ADM/src/zl_admit.c" "$ZLOG/src/zl_log.c" $HWSRC "$CAP/src/zl_cap.c" $RINGSRC -lm -o "$ROOT/usr/bin/zl-audiod"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $HWINC $LOGINC -I"$AUD/include" $ADMINC "$AUD/tests/zl-audio-test.c" "$AUD/src/zl_audio.c" "$AUD/src/zl_audiod.c" "$ADM/src/zl_admit.c" "$ADM/src/zl_admitd.c" "$ZLOG/src/zl_log.c" "$HWD/src/zl_hwd.c" $HWSRC "$CAP/src/zl_cap.c" "$CAP/src/zl_capd.c" $RINGSRC -lm -o "$ROOT/usr/bin/zl-audio-test"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread -I"$AUD/include" -I"$HWD/include" -I"$RING/include" -I"$TRACE/include" "$AUD/zl-play.c" "$AUD/src/zl_audio.c" "$HWD/src/zl_hw.c" "$RING/src/zl_ring.c" "$TRACE/src/zl_trace.c" -lm -o "$ROOT/usr/bin/zl-play"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-audiod" "$ROOT/usr/bin/zl-audio-test" "$ROOT/usr/bin/zl-play"
# zl-sensord (architecture/services/sensord/): gyro + accel -> /hw/orientation
SDD="$HERE/../../services/sensord"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $HWINC $LOGINC $ADMINC "$SDD/zl-sensord.c" "$SDD/src/zl_sensord.c" "$ADM/src/zl_admit.c" "$ZLOG/src/zl_log.c" $HWSRC $RINGSRC -lm -o "$ROOT/usr/bin/zl-sensord"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -pthread $HWINC $LOGINC $ADMINC "$SDD/tests/zl-sensor-test.c" "$SDD/src/zl_sensord.c" "$ADM/src/zl_admit.c" "$ZLOG/src/zl_log.c" "$HWD/src/zl_hwd.c" $HWSRC "$CAP/src/zl_cap.c" $RINGSRC -lm -o "$ROOT/usr/bin/zl-sensor-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-sensord" "$ROOT/usr/bin/zl-sensor-test"
# zl-admitd + zl-admit (architecture/services/admit/): RT contract admission
ADMSRC="$ADM/src/zl_admitd.c $ADM/src/zl_admit.c $HWD/src/hwmap.c $HWD/src/zl_hw.c"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$ADM/include" -I"$HWD/include" "$ADM/zl-admitd.c" $ADMSRC -lm -o "$ROOT/usr/bin/zl-admitd"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$ADM/include" "$ADM/zl-admit.c" "$ADM/src/zl_admit.c" -o "$ROOT/usr/bin/zl-admit"
"${CC_PREFIX}gcc" -std=gnu11 -O2 -Wall -static -I"$ADM/include" -I"$HWD/include" "$ADM/tests/zl-admit-test.c" $ADMSRC -lm -o "$ROOT/usr/bin/zl-admit-test"
"${CC_PREFIX}strip" "$ROOT/usr/bin/zl-admitd" "$ROOT/usr/bin/zl-admit" "$ROOT/usr/bin/zl-admit-test"

( cd "$ROOT" && find . -print0 | cpio --null -o -H newc --owner root:root 2>/dev/null ) | gzip -9 > "$WORK/initramfs.cpio.gz"
ls -lh "$WORK/initramfs.cpio.gz"
