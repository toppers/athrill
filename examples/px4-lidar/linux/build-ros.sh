# In the ROS 2 container (build-image.sh): the agent, the messages and the nodes into /demo, and then all files that the
# three programs open, into /work/root
set -e
. /opt/ros/jazzy/setup.sh
cd /tmp
build() {	# <source> [options for CMake]
	source=$1; shift
	cmake -S "$source" -B "/tmp/build/$(basename "$source")" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/demo -DCMAKE_PREFIX_PATH=/demo \
		-DBUILD_TESTING=OFF "$@" > /tmp/log 2>&1 && cmake --build "/tmp/build/$(basename "$source")" --parallel "${JOBS:-4}" >> /tmp/log 2>&1 \
		&& cmake --install "/tmp/build/$(basename "$source")" >> /tmp/log 2>&1 || { tail -30 /tmp/log; exit 1; }
	grep -i "warning:" /tmp/log | sort | uniq -c || true
}
build /work/src/micro-xrce-dds-agent -DUAGENT_SUPERBUILD=OFF -DUAGENT_USE_SYSTEM_LOGGER=ON -DUAGENT_P2P_PROFILE=OFF \
	-DUAGENT_CED_PROFILE=ON -DCMAKE_CXX_FLAGS=-DFMT_DEPRECATED_OSTREAM
build /work/src/px4_msgs
export AMENT_PREFIX_PATH=/demo:$AMENT_PREFIX_PATH LD_LIBRARY_PATH=/demo/lib:$LD_LIBRARY_PATH
build /example/ros2
PROGRAMS="/demo/bin/MicroXRCEAgent /demo/bin/px4_tour /demo/bin/points_node /usr/sbin/sshd"
# Messages that a changed node may want, too
MESSAGES="std_msgs geometry_msgs sensor_msgs nav_msgs tf2_msgs visualization_msgs builtin_interfaces"
export LD_DEBUG=files
LD_DEBUG_OUTPUT=/tmp/open-agent timeout -s INT 3 /demo/bin/MicroXRCEAgent udp4 -p 8888 -v 4 < /dev/null > /dev/null 2>&1 || true
LD_DEBUG_OUTPUT=/tmp/open-tour timeout -s INT 4 /demo/bin/px4_tour > /dev/null 2>&1 || true
LD_DEBUG_OUTPUT=/tmp/open-points timeout -s INT 4 /demo/bin/points_node > /dev/null 2>&1 || true
unset LD_DEBUG
rm -rf /work/root; ROOT=/work/root; mkdir -p $ROOT
for name in $MESSAGES; do ls /opt/ros/jazzy/lib/lib"${name}"__*.so | grep -v _py; done > /tmp/messages
# shellcheck disable=SC2046,SC2086
{ cat /tmp/messages; ldd $PROGRAMS $(cat /tmp/messages) | grep -o '/[^ )]*'; grep -ohE 'calling init: .*' /tmp/open-* | sed 's/calling init: //'; } | sed 's/:$//' | sort -u > /tmp/files
while read -r file; do
	[ -f "$file" ] || continue
	mkdir -p "$ROOT$(dirname "$file")"; cp -L "$file" "$ROOT$file"
done < /tmp/files
for file in $PROGRAMS; do mkdir -p "$ROOT$(dirname "$file")"; cp "$file" "$ROOT$file"; done
INDEX=share/ament_index/resource_index
mkdir -p "$ROOT/opt/ros/jazzy/$INDEX" "$ROOT/demo/$INDEX"
cp -r "/opt/ros/jazzy/$INDEX/rmw_typesupport" "/opt/ros/jazzy/$INDEX/packages" "$ROOT/opt/ros/jazzy/$INDEX/"
cp -r "/demo/$INDEX/packages" "$ROOT/demo/$INDEX/"
# shellcheck disable=SC2046
strip --strip-unneeded $(for file in $PROGRAMS; do echo "$ROOT$file"; done) $(find $ROOT -name '*.so*') 2> /dev/null || true
# the versions of all packages of Ubuntu and ROS whose files are in the image, for their licences and sources
while read -r file; do dpkg -S "$(readlink -f "$file")" 2> /dev/null | cut -d: -f1; done < /tmp/files | sort -u \
	| xargs dpkg-query -W -f '${Package} ${Version} ${source:Package}\n' > /work/packages.txt
wc -l /tmp/files /work/packages.txt; du -sm $ROOT
