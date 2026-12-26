# ROS 2 on Athrill

For people who write ROS 2 nodes. It takes the [demo with PX4 and a 3D LiDAR](px4-lidar-demo.md) and shows how to look at
its topics, change a node, and exchange it while the vehicle flies.

# What it is for

Your nodes run on a virtual companion computer: Linux on an Armv8-A CPU. It is joined to a virtual flight controller with
PX4's own firmware by a serial line, and to a LiDAR by a network cable. All of it runs in one process on your PC.

| | Nodes in Docker, with a simulator | On Athrill | On the vehicle |
|---|---|---|---|
| The program | built for the PC | the file that a Raspberry Pi with ROS 2 Jazzy runs (arm64) | |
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
3. The Docker image with ROS 2, `ssh` and the tools for the disk, and the definitions of PX4's messages. Once, a few minutes:

```bash
cd "$HOME/px4-lidar"
docker build --platform linux/arm64 -t athrill-px4-lidar athrill/examples/px4-lidar/linux
git clone https://github.com/PX4/px4_msgs.git && git -C px4_msgs checkout -q 86d8239e962f6939e05c3737784f60c02fa884db
docker run --rm --platform linux/arm64 -v "$PWD:/parts" athrill-px4-lidar bash -c 'cmake -S /parts/px4_msgs -B /tmp/b -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DCMAKE_INSTALL_PREFIX=/parts/px4_msgs/install && cmake --build /tmp/b --parallel && cmake --install /tmp/b'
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
- When a listener's packets arrive depends on the host, so a flight with one is not the same to the bit. Without one, it is.

# 2. Change a node

The nodes are in [`examples/px4-lidar/ros2`](../examples/px4-lidar/ros2): `points_node` makes `/points` from the packets of the LiDAR,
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

The same command, while a flight runs that has `ROS_PORT=7711` and started with `nodes.img`, so do step 3 once before. It then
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
ssh -i nodes/key -o StrictHostKeyChecking=no root@192.168.77.2
```

There, `ps`, `top`, `cat /tmp/points.txt` and the other commands of BusyBox work. The key is made on your computer by
`swap-node.sh`; without `nodes.img` there is no `ssh`. Only your computer can reach the port.

# A node of your own

1. Put its source into `examples/px4-lidar/ros2`, with an `add_executable` and its packages in `CMakeLists.txt`.
2. `swap-node.sh "$HOME/px4-lidar" <name>` puts it on the disk.
3. Start it in [`linux/commands.txt`](../examples/px4-lidar/linux/commands.txt), which has what is typed on the console at the start.

The image has `rclcpp`, PX4's messages and `std_msgs`, `geometry_msgs`, `sensor_msgs`, `nav_msgs`, `tf2_msgs` and
`visualization_msgs`. A node that needs more libraries needs a new image:
[`linux/build-image.sh`](../examples/px4-lidar/linux/build-image.sh).

# When something does not work

| What you see | Why, and what to do |
|---|---|
| `ros2 topic list` has only `/parameter_events` and `/rosout` | The flight runs without `ROS_PORT`, has ended, or Linux is still starting (some seconds) |
| `no flight with ROS_PORT=7711 is running` | The node is on the disk all the same; the next flight has it |
| `no ssh in the flight` | It started before there was a `nodes.img`: start it again |
| `the image lacks what the new ... needs` | See [A node of your own](#a-node-of-your-own) |
| The records of two flights differ | Something outside was joined, or `nodes.img` is another one |
