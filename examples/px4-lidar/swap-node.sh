#!/bin/sh
# Builds a node of ros2/ in Docker and gives it to the Linux computer (docs/px4-lidar-demo.md):
#   swap-node.sh <directory with the repositories> points_node|px4_tour
# The next flight has it, from the disk nodes.img. A flight that runs with ROS_PORT and started with such a disk gets it
# at once, by scp and ssh: the node is stopped and started again with the same arguments. px4_tour steers the vehicle and
# is not changed in the air. Without nodes.img, the flights have the nodes of the image.
#   ROS_PORT   the port of run.sh (default 7711)
#   ROS_IMAGE  the Docker image of linux/Dockerfile (default athrill-px4-lidar)
set -e
if [ "$1" != --in-docker ]; then
	[ $# = 2 ] || { echo "usage: $0 <directory of the parts> points_node|px4_tour" >&2; exit 1; }
	HERE=$(cd "$(dirname "$0")" && pwd); PARTS=$(cd "$1" && pwd)
	[ -d "$PARTS/px4_msgs/install" ] || { echo "missing: $PARTS/px4_msgs/install (docs/px4-lidar-demo.md)" >&2; exit 1; }
	docker run --rm --platform linux/arm64 -v "$HERE:/example:ro" -v "$PARTS:/parts" --entrypoint bash "${ROS_IMAGE:-athrill-px4-lidar}" /example/swap-node.sh --in-docker build "$2"
	[ "$2" != px4_tour ] || { echo "px4_tour steers the vehicle: the next flight has the new one"; exit 0; }
	# The card has one cable: a shell of host-ros.sh has it already
	if [ -n "$(docker ps -q -f name=^athrill-host-ros$)" ]; then
		exec docker exec athrill-host-ros bash athrill/examples/px4-lidar/swap-node.sh --in-docker send "$2"
	fi
	python3 -c 'import socket, sys; socket.create_connection(("127.0.0.1", int(sys.argv[1])), 2)' "${ROS_PORT:-7711}" 2> /dev/null \
		|| { echo "no flight with ROS_PORT=${ROS_PORT:-7711} is running"; exit 0; }
	exec "$HERE/host-ros.sh" "$PARTS" bash athrill/examples/px4-lidar/swap-node.sh --in-docker send "$2"
fi

NODES=/parts/nodes; NODE=$3
if [ "$2" = build ]; then
	. /opt/ros/jazzy/setup.bash; . /parts/px4_msgs/install/share/px4_msgs/local_setup.bash
	mkdir -p $NODES/bin
	{ cmake -S /example/ros2 -B $NODES/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/parts/px4_msgs/install \
		&& cmake --build $NODES/build --target "$NODE"; } > $NODES/build.txt 2>&1 || { tail -40 $NODES/build.txt; exit 1; }
	strip -o "$NODES/bin/$NODE" "$NODES/build/$NODE"
	[ -f $NODES/key ] || ssh-keygen -q -t ed25519 -N '' -C athrill -f $NODES/key
	[ -f $NODES/host ] || ssh-keygen -q -t ed25519 -N '' -C athrill -f $NODES/host
	# The disk, made anew: the nodes, and what sshd needs
	D=/tmp/disk; mkdir -p $D/ssh; cp -r $NODES/bin $D/; cp $NODES/host $D/ssh/; cp $NODES/key.pub $D/ssh/authorized_keys
	cat > $D/ssh/sshd_config <<-'X'
		HostKey /nodes/ssh/host
		AuthorizedKeysFile /nodes/ssh/authorized_keys
		PasswordAuthentication no
		KbdInteractiveAuthentication no
		StrictModes no
		UseDNS no
		KexAlgorithms curve25519-sha256
		Subsystem sftp internal-sftp
		SetEnv PATH=/nodes/bin:/demo/bin:/bin:/sbin:/usr/bin:/usr/sbin LD_LIBRARY_PATH=/demo/lib:/opt/ros/jazzy/lib AMENT_PREFIX_PATH=/demo:/opt/ros/jazzy
	X
	chown -R root:root $D; chmod 600 $D/ssh/*
	mke2fs -q -t ext4 -U 6e6f6465-7300-4000-8000-000000000001 -d $D /tmp/nodes.img 64M > /dev/null; cp /tmp/nodes.img /parts/nodes.img
	echo "built: $NODE; the next flight has it"
	exit
fi

cp $NODES/key /tmp/key; chmod 600 /tmp/key
SSH="-i /tmp/key -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=20 -o ControlMaster=auto -o ControlPath=/tmp/control -o ControlPersist=20"
# shellcheck disable=SC2086
scp -q $SSH "$NODES/bin/$NODE" "root@192.168.77.2:/nodes/bin/.$NODE.new" \
	|| { echo "no ssh in the flight: it has ended, or started without nodes.img. The next one has the new $NODE" >&2; exit 1; }
# shellcheck disable=SC2086
exec ssh $SSH root@192.168.77.2 sh -s "$NODE" <<'X'
node=$1; new=/nodes/bin/.$node.new
missing=$(/lib/ld-linux-aarch64.so.1 --list $new 2>&1 | grep -E 'not found|error')
[ -z "$missing" ] || { echo "the image lacks what the new $node needs; the old one goes on:"; echo "$missing"; rm $new; exit 1; }
mv $new /nodes/bin/$node
old=$(pidof $node) || { echo "$node was not running: the new one is there for its next start"; exit; }
output=$(readlink /proc/$old/fd/1); IFS='
'
set -- $(tr '\0' '\n' < /proc/$old/cmdline)
kill -INT $old; n=0; while [ -d /proc/$old ]; do sleep 0.1; n=$((n+1)); [ $n -lt 100 ] || kill -KILL $old; done
setsid "$@" >> "$output" 2>&1 < /dev/null &
sleep 1; pidof $node > /dev/null || { echo "the new $node ended:"; tail -5 "$output"; exit 1; }
echo "swapped: $*"
X
