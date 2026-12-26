#!/bin/sh
# PX4 and Linux with ROS 2 in one process, with a 3D LiDAR in Gazebo (docs/px4-lidar-demo.md):
#   run.sh <directory with the repositories, builds and downloads> [<directory for the records>]
# Run it inside the pixi environment of athrill-device/board/gazebo (gz-sim, dtc).
#   SECONDS_OF_FLIGHT  simulated time (default 82)
#   WORLD              another world.json.in
#   ROS_PORT           lets the ROS 2 of the host join by this port: host-ros.sh
#   REAL_TIME          1: waits so that the simulated time does not run ahead of the real time
set -e
[ $# = 1 ] || [ $# = 2 ] || { echo "usage: $0 <directory of the parts> [<directory for the records>]" >&2; exit 1; }
HERE=$(cd "$(dirname "$0")" && pwd); PARTS=$(cd "$1" && pwd); OUT=${2:-$PARTS/px4-lidar-run}; mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
S=${SECONDS_OF_FLIGHT:-82}
case "$(uname -s)" in Darwin) SO=dylib ;; *) SO=so ;; esac
ATHRILL=$PARTS/build-stm32/athrill3; CPU=$PARTS/build-armv8a/athrill-cpu-armv8a.so; BUS=$PARTS/build-device/athrill_device_bus.so
WORLD_LIBRARY=$PARTS/build-gz/libhako_sensor_device_gz.$SO; PX4=$PARTS/px4_fmu-v5_default.elf; LINUX=$PARTS/linux-px4-lidar.elf
DEVICE=$PARTS/athrill-device; X500=$DEVICE/board/gazebo/examples/px4-x500; MODELS=$PARTS/PX4-gazebo-models/models
for f in "$ATHRILL" "$CPU" "$BUS" "$WORLD_LIBRARY" "$PX4" "$LINUX" "$X500/run.sh" "$MODELS/x500_lidar_2d/model.sdf"; do
	[ -e "$f" ] || { echo "missing: $f" >&2; exit 1; }
done
command -v dtc > /dev/null || { echo "dtc not found: run inside the pixi environment of athrill-device/board/gazebo" >&2; exit 1; }

# The LiDAR's network card
if [ ! -e "$OUT/lidar-net.so" ] || [ "$HERE/lidar_net.cpp" -nt "$OUT/lidar-net.so" ]; then
	F="-O2 -Wall -Wextra -fPIC -fvisibility=hidden -DATHRILL_DEVICE_STANDALONE_TYPES -DATHRILL_ADDRESS_WIDTH=64 -I$DEVICE/include -I$DEVICE/src/models -I$DEVICE/src"
	for part in virtio_net virtio_mmio; do
		# shellcheck disable=SC2086
		${CC:-cc} -std=c11 $F -Wno-missing-field-initializers -c "$DEVICE/src/models/$part.c" -o "$OUT/$part.o"
	done
	# shellcheck disable=SC2086
	${CXX:-c++} -std=c++17 $F -shared "$HERE/lidar_net.cpp" "$OUT/virtio_net.o" "$OUT/virtio_mmio.o" -o "$OUT/lidar-net.so"
fi

# PX4's SD card and F-RAM with the parameters of the x500: made once, by athrill-device's example. A flight has a copy.
ATHRILL_WORK_DIR=$OUT/first ATHRILL_PREPARE_ONLY=1 ATHRILL_TARGET_ROOT=$PARTS/athrill-target-stm32 PX4_GZ_MODELS=$MODELS \
	"$X500/run.sh" "$PX4" "$ATHRILL" "$WORLD_LIBRARY"
cp "$OUT/first/fram.bin" "$OUT/first/sd.img" "$OUT/"
# The disk of Linux with the nodes of swap-node.sh. An empty one: the nodes of the image
if [ -f "$PARTS/nodes.img" ]; then cp "$PARTS/nodes.img" "$OUT/"; else dd if=/dev/zero of="$OUT/nodes.img" bs=1024 count=64 2> /dev/null; fi

{ dtc -q -I dtb -O dts "$DEVICE/boards/pixhawk4/pixhawk4-hakoniwa.dtb"; cat "$X500/pixhawk4-hakoniwa-sensors-lite.overlay" "$HERE/px4/board.overlay"; } > "$OUT/px4.dts"
dtc -q -I dts -O dtb -o "$OUT/px4.dtb" "$OUT/px4.dts"
dtc -q -I dts -O dtb -o "$OUT/linux.dtb" "$HERE/linux/board.dts"
sed "s|@PX4_GZ_MODELS@|$MODELS|" "${WORLD:-$HERE/world.json.in}" > "$OUT/world.json"

{ cat "$HERE/px4/device.txt"
  echo "DEVICE_CONFIG_STM32_FRAM_FILE $OUT/fram.bin
DEVICE_CONFIG_STM32_SDCARD_IMAGE $OUT/sd.img
DEVICE_CONFIG_DEVICE_TREE $OUT/px4.dtb
DEVICE_CONFIG_STM32_UART_RX_FILE $HERE/px4/start.nsh
DEVICE_CONFIG_STM32_UART_RX_DELAY_MS 1000
DEVICE_CONFIG_DEVICE_PLUGIN_0 hakoniwa%2Csensor-device=$WORLD_LIBRARY
DEVICE_CONFIG_DEVICE_PLUGIN_1 hakoniwa%2Csensor-instance=$WORLD_LIBRARY
HAKO_AIRCRAFT_CONFIG_PATH $OUT/world.json
HAKO_SENSOR_DEVICE_SENSORS $HERE/sensors/sensors.json"; } > "$OUT/px4-device.txt"
{ cat "$HERE/linux/device.txt"
  echo "DEVICE_CONFIG_DEVICE_TREE $OUT/linux.dtb
DEVICE_CONFIG_PL011_RX_FILE $HERE/linux/commands.txt
DEVICE_CONFIG_DEVICE_PLUGIN_0 hakoniwa%2Clidar-net=$OUT/lidar-net.so
DEVICE_CONFIG_DEVICE_PLUGIN_1 hakoniwa%2Csensor-instance=$WORLD_LIBRARY"
  echo "DEVICE_CONFIG_DISK_nodes $OUT/nodes.img"
  [ -z "$ROS_PORT" ] || echo "DEVICE_CONFIG_ETHERNET_TCP_PORT $ROS_PORT"
  # The two computers keep the same time: that one of them waits is enough
  [ "${REAL_TIME:-0}" = 0 ] || echo "DEBUG_FUNC_REAL_TIME 1
DEBUG_FUNC_PROGRESS_MSEC 100"; } > "$OUT/linux-device.txt"

echo "flying $S s of simulated time; the records are in $OUT"
begin=$(date +%s)
status=0
"$ATHRILL" --device-bus "$BUS" --bus-config "$HERE/buses.json" \
	--machine -c1 -m "$HERE/px4/memory.txt" -d "$OUT/px4-device.txt" --console-log "$OUT/px4.txt" --log "$OUT/px4.log" \
		-t $((S * 216000000)) "$PX4" \
	--machine --cpu "$CPU" -c1 -m "$HERE/linux/memory.txt" -d "$OUT/linux-device.txt" --console-log "$OUT/linux.txt" --log "$OUT/linux.log" \
		-t $((S * 100000000)) "$LINUX" > "$OUT/athrill.txt" 2>&1 || status=$?
echo "$(($(date +%s) - begin)) s of real time"
[ "${REAL_TIME:-0}" = 0 ] || awk -F '[= ]' '/^PROGRESS/ { late = ($7 - $5) / 1e6; if (late > most) { most = late; at = $5 / 1e6 } }
	END { if (most < 0.1) print "kept real time"
	      else printf "NOT in real time: up to %.1f s late, at %.0f s of simulated time; %.1f s at the end\n", most, at, late }' "$OUT/athrill.txt"
grep -o 'LIDAR3D: .*' "$OUT/athrill.txt" || true
grep -aE 'stop . reached|PASS|FAILED|^points:' "$OUT/linux.txt" || { grep "^ERROR" "$OUT/athrill.txt" >&2 || true; echo "the flight did not finish: see $OUT" >&2; exit 1; }
[ $status = 0 ] && grep -aq 'PASS: 8 stops' "$OUT/linux.txt"
