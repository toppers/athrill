#!/bin/sh
# ROS 2 on the host, in Docker, together with the ROS 2 of the flight (docs/px4-lidar-demo.md):
#   host-ros.sh <directory with the repositories> [<command> ...]
# Start it before or during a flight that run.sh does with ROS_PORT=7711. Without a command it opens a shell.
#   ROS_PORT   the port of run.sh (default 7711)
#   ROS_IMAGE  a Docker image with ROS 2 Jazzy: linux/Dockerfile (default athrill-px4-lidar)
set -e
[ $# -ge 1 ] || { echo "usage: $0 <directory of the parts> [<command> ...]" >&2; exit 1; }
PARTS=$(cd "$1" && pwd); shift
[ $# -gt 0 ] || set -- bash
TTY=; [ -t 0 ] && TTY=-t
# Athrill listens on 127.0.0.1 only
case "$(docker info --format '{{.OperatingSystem}}')" in "Docker Desktop") NET=; HOST=host.docker.internal ;; *) NET="--network host"; HOST=127.0.0.1 ;; esac
# shellcheck disable=SC2086
exec docker run --rm --platform linux/arm64 --name athrill-host-ros -i $TTY --cap-add NET_ADMIN --device /dev/net/tun $NET \
	-v "$PARTS:/parts" -w /parts --entrypoint bash "${ROS_IMAGE:-athrill-px4-lidar}" -c '
	. /opt/ros/jazzy/setup.bash; M=px4_msgs/install/share/px4_msgs/local_setup.bash; [ ! -f $M ] || . $M
	exec python3 athrill-device/tools/ethernet_tap.py "$0" 192.168.77.1/24 "$@"' "$HOST:${ROS_PORT:-7711}" "$@"
