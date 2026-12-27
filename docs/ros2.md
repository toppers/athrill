# ROS 2 on Athrill

For people who write ROS 2 nodes. It takes the [demo with PX4 and a 3D LiDAR](px4-lidar-demo.md) and shows how to look at
its topics, change a node, exchange it while the vehicle flies, and add a node of your own.

| What you want | Command, or section |
|---|---|
| Fly, and let the ROS 2 of the PC join | `ROS_PORT=7711` before the command of the flight: [step 1](#1-look-at-the-topics) |
| A shell with ROS 2 that sees the topics | `host-ros.sh` |
| Build a node and give it to the virtual Linux, also during a flight | `swap-node.sh`: [steps 2 to 4](#2-change-a-node) |
| Log in to the virtual Linux | `ssh`: [Work on the virtual Linux](#work-on-the-virtual-linux) |
| Add a node | [A node of your own](#a-node-of-your-own) |
| Feel how long a flight takes | `REAL_TIME=1`: [Fly in real time](px4-lidar-demo.md#fly-in-real-time) |

# What it is for

Your nodes run on a virtual companion computer: Linux on an Armv8-A CPU. It is joined to a virtual flight controller with
PX4's own firmware by a serial line, and to a LiDAR by a network cable. All of it runs in one process on your PC.

| | Nodes in Docker, with a simulator | On Athrill | On the vehicle |
|---|---|---|---|
| The nodes | built for the PC | the file that a Raspberry Pi with ROS 2 Jazzy runs (arm64) | |
| PX4 | built for the PC (SITL) | the firmware file of the board | |
| Between the two | UDP | a serial line at 921600 baud, with the agent on Linux | |
| The CPU's time | that of the PC | limited, and the same in every run | that of the board |
| The same run again | differs a little | the same to the bit, unless something outside joins | differs |
| Stop everything and look | the parts one by one | both computers and the world stop together | not in the air |

It does not replace the first or the last column. Write the logic of a node in Docker, where it is faster. Come here for
what lies between the nodes and the hardware: the order in which things start, the serial line, messages that are late when
the CPU is busy.

What it is not:

- **Not a model of the speed of a Raspberry Pi.** The CPU counts one clock for each instruction, at 100 MHz, with one core.
  A node is slower there than on a Pi 4, and the numbers do not carry over.
- No GPU, camera or USB. The devices are those of [the board](../examples/px4-lidar/linux/board.dts).
- ROS 2 Jazzy, C++ nodes. Python and other distributions were not tried.

# Before you start

1. Do the [demo](px4-lidar-demo.md#run-it-with-gazebo) once, up to `PASS: 8 stops`. The directory is `$HOME/px4-lidar`.
2. Docker, on a computer with an Arm CPU: an Apple silicon Mac, or Linux on arm64. The nodes are built for arm64 there. On
   a PC with an Intel or AMD CPU, Docker has to emulate that; it was not tried.
3. The Docker image with ROS 2, `ssh` and the tools for the disk (2.8 GB), and the definitions of PX4's messages. Once:

```bash
cd "$HOME/px4-lidar"
docker build --platform linux/arm64 -t athrill-px4-lidar athrill/examples/px4-lidar/linux
git clone https://github.com/PX4/px4_msgs.git && git -C px4_msgs checkout -q 86d8239e962f6939e05c3737784f60c02fa884db
docker run --rm --platform linux/arm64 -v "$PWD:/parts" athrill-px4-lidar bash -c 'cmake -S /parts/px4_msgs -B /tmp/b -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DCMAKE_INSTALL_PREFIX=/parts/px4_msgs/install && cmake --build /tmp/b --parallel 4 && cmake --install /tmp/b'
```

# 1. Look at the topics

In a second terminal, a shell with ROS 2 that is joined to the network of the virtual Linux:

```bash
"$HOME/px4-lidar/athrill/examples/px4-lidar/host-ros.sh" "$HOME/px4-lidar"
```

In the first one, the flight of the demo, with `ROS_PORT=7711`:

```bash
cd "$HOME/px4-lidar/athrill-device/board/gazebo"
env -u DYLD_LIBRARY_PATH ROS_PORT=7711 pixi run "$HOME/px4-lidar/athrill/examples/px4-lidar/run.sh" "$HOME/px4-lidar"
```

In the shell with ROS 2, at any time of the flight:

```bash
ros2 topic list
ros2 topic hz /points
ros2 topic echo --once /fmu/out/vehicle_local_position_v1
```

- The times in the messages are those of the simulation. `ros2 topic hz` counts by the clock of the host.
- The first message can take some seconds: Linux has one busy core.
- `exit` leaves the shell. The flight goes on without it, and ends by itself after 82 s of simulated time. Ctrl+C in its
  terminal ends it at once.
- When a listener's packets arrive depends on the host, so a flight with one is not the same to the bit. Without one, it is.

# 2. Change a node

The nodes are in [`examples/px4-lidar/ros2`](../examples/px4-lidar/ros2): `points_node` makes `/points` from the packets
of the LiDAR,
`px4_tour` flies the route. For a change that is easy to see, let `points_node` send every fourth direction only. In `main`
of `points_node.cpp`, `1U` becomes `4U`:

```cpp
rclcpp::spin(std::make_shared<PointsNode>(argc < 2 ? 4U : static_cast<unsigned>(std::atoi(argv[1]))));
```

# 3. Give it to the virtual Linux

```bash
"$HOME/px4-lidar/athrill/examples/px4-lidar/swap-node.sh" "$HOME/px4-lidar" points_node
```

It builds the node in Docker and puts it on a small disk, `nodes.img`. **The next flight has it.** The nodes on the disk come
before those of the image. To go back to the image's nodes, delete `nodes.img`.

# 4. Exchange it during a flight

The same command, while a flight runs that has `ROS_PORT=7711` and started with `nodes.img`, so do step 3 once before.
It then
sends the node with `scp` and starts it again with `ssh`, with the arguments it had.

```text
built: points_node; the next flight has it
swapped: points_node
```

On a Mac with an M2 Pro this took 22 to 27 s, the build included. `/points` paused for 4 s of simulated time, the clouds then
had about 2,600 points where they had had about 12,000, and the vehicle went on to its eight stops.

- If the new node needs a library that the image lacks, the command says so, and the old node goes on.
- `px4_tour` steers the vehicle, and PX4 would lose its commands for some seconds. It is not exchanged in the air: the next
  flight has the new one.
- What you write to the disk during a flight is gone after it. `swap-node.sh` keeps its nodes for all flights that follow.

# Work on the virtual Linux

During such a flight, from the shell of step 1:

```bash
ssh -i nodes/key -o StrictHostKeyChecking=no -o ServerAliveInterval=5 root@192.168.77.2
```

There, `ps`, `top`, `cat /tmp/points.txt` and the other commands of BusyBox work. The key is made on your computer by
`swap-node.sh`; without `nodes.img` there is no `ssh`. Only your computer can reach the port.

# A node of your own

An example: a node that tells how far away the nearest obstacle is. It listens to `/points` on the virtual Linux and
publishes `/nearest`.

1. The source, `examples/px4-lidar/ros2/nearest_node.cpp`:

```cpp
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/point_cloud2.hpp>
#include <sensor_msgs/point_cloud2_iterator.hpp>
#include <std_msgs/msg/float32.hpp>

int main(int argc, char **argv)
{
	rclcpp::init(argc, argv);
	auto node = std::make_shared<rclcpp::Node>("nearest_node");
	auto nearest = node->create_publisher<std_msgs::msg::Float32>("/nearest", 10);
	auto points = node->create_subscription<sensor_msgs::msg::PointCloud2>("/points", rclcpp::SensorDataQoS(),
		[nearest](sensor_msgs::msg::PointCloud2::ConstSharedPtr cloud) {
			std_msgs::msg::Float32 distance;
			distance.data = std::numeric_limits<float>::infinity();
			for (sensor_msgs::PointCloud2ConstIterator<float> p(*cloud, "x"); p != p.end(); ++p) {
				distance.data = std::min(distance.data, std::hypot(p[0], p[1], p[2]));
			}
			nearest->publish(distance);
		});
	rclcpp::spin(node);
	rclcpp::shutdown();
	return 0;
}
```

2. In `CMakeLists.txt` beside it, before `install`:

```cmake
find_package(std_msgs REQUIRED)
add_executable(nearest_node nearest_node.cpp)
ament_target_dependencies(nearest_node rclcpp sensor_msgs std_msgs)
```

3. Build it and put it on the disk:

```bash
"$HOME/px4-lidar/athrill/examples/px4-lidar/swap-node.sh" "$HOME/px4-lidar" nearest_node
```

4. Start a flight with `ROS_PORT=7711` and the shell of step 1. In the shell, start the node on the virtual Linux, and
   listen on your side:

```bash
ssh -i nodes/key -o StrictHostKeyChecking=no root@192.168.77.2 'setsid nearest_node > /tmp/nearest.txt 2>&1 < /dev/null &'
ros2 topic echo /nearest std_msgs/msg/Float32
```

From then on `swap-node.sh` exchanges it like `points_node`. To have it in every flight, start it in
[`linux/commands.txt`](../examples/px4-lidar/linux/commands.txt), which has what is typed on the console at the start.

The image has the libraries of `rclcpp`, PX4's messages and `std_msgs`, `geometry_msgs`, `sensor_msgs`, `nav_msgs`,
`tf2_msgs` and `visualization_msgs`. A node that needs more libraries needs a new image:
[`linux/build-image.sh`](../examples/px4-lidar/linux/build-image.sh).

# When something does not work

| What you see | Why, and what to do |
|---|---|
| `ros2 topic list` has only `/parameter_events` and `/rosout` | The flight runs without `ROS_PORT`, has ended, or Linux is still starting (some seconds) |
| `no flight with ROS_PORT=7711 is running` | The node is on the disk all the same; the next flight has it |
| `no ssh in the flight` | It started before there was a `nodes.img`: start it again |
| `the image lacks what the new ... needs` | See [A node of your own](#a-node-of-your-own) |
| An `ssh` shell no longer answers | The flight has ended; to `ssh` it is a computer without power. With `ServerAliveInterval=5` it ends by itself after some 15 s; Enter, `~`, `.` ends it at once |
| The records of two flights differ | Something outside was joined, or `nodes.img` is another one |

# Clean up

- Your changes to the nodes: `git -C "$HOME/px4-lidar/athrill" status` shows them.
- The nodes on the disk: delete `nodes.img` and `nodes` in `$HOME/px4-lidar`.
- The Docker image: `docker rmi athrill-px4-lidar`.
- Everything else is in `$HOME/px4-lidar`.
