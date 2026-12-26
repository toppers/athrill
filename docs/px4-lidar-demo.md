# Demo: PX4 and a Linux computer with a 3D LiDAR

A drone takes off and flies to eight waypoints between walls and pillars. PX4 runs on one virtual computer, and ROS 2 on
Linux on another, which commands the flight and receives a 3D LiDAR. Both computers, the sensors and the physics are in one
process of `athrill3`.

# Architecture

![Architecture](images/px4-lidar-demo.svg)

From the top of the figure to the bottom:

- **Conductor.** The two computers share one virtual time, and neither is more than 1 ms ahead of the other
  ([several machines](multi-instance.md)). How fast the host is does not matter to them.
- **Flight controller.** A Pixhawk 4 on the target
  [athrill-target-stm32](https://github.com/hakoniwalab/athrill-target-stm32), with PX4's own firmware for that board,
  `px4_fmu-v5_default` v1.17.0. Its drivers read the chips over SPI, I2C and serial lines, as on the real board.
- **Companion computer.** Linux 6.12 with ROS 2 Jazzy on the target
  [athrill-target-armv8a](https://github.com/hakoniwalab/athrill-target-armv8a). The node `px4_tour` flies the vehicle in
  PX4's offboard mode, and `points_node` makes the topic `/points` from the LiDAR's packets. The route is fixed: the points
  do not steer the vehicle.
- **Serial line.** PX4's uXRCE-DDS client talks to the Micro XRCE-DDS Agent through the
  [device bus](https://github.com/hakoniwalab/athrill-device/blob/main/docs/device-bus.md), which delivers what one computer
  sent to the other, by virtual time.
- **LiDAR.** 16 rings of 960 directions, 10 scans a second, with noise of 3 cm. It is at the other end of the network cable
  of the Linux computer and sends the packets of a VLP-16.
- **Sensor implementations.** Each sensor names the library that computes its values, so one can be exchanged without the
  others ([sensor host](https://github.com/hakoniwalab/athrill-device/blob/main/docs/sensor-host.md)).
- **Physics.** Gazebo or [Hakoniwa Drone](https://github.com/toppers/hakoniwa-drone-core) (MuJoCo). It gives the true motion
  to the sensors of the flight controller, and hands its world over to the library of the LiDAR, which casts the rays in it
  ([physics interface](https://github.com/hakoniwalab/athrill-device/blob/main/docs/physics-interface.md)).

# Sequence

What happens during the flight. The two computers run at the same time, each in a thread of its own:

```mermaid
sequenceDiagram
    participant N as ROS 2 nodes (Linux)
    participant L as 3D LiDAR
    participant C as Conductor and device bus
    participant P as PX4 (Pixhawk 4)
    participant W as Physics and sensors
    loop every 1 ms of virtual time
        C->>N: may run 1 ms more
        C->>P: may run 1 ms more
        loop every 0.5 ms
            P->>W: motor commands
            W->>W: one step of the physics
            W->>P: IMU, and the other chips when they are due
        end
        N-->>C: the end of the 1 ms
        P-->>C: the end of the 1 ms
    end
    Note over L,W: every 100 ms
    W->>L: a scan: rays cast in the world, noise added
    L->>N: 40 packets, over the next 100 ms
    N->>N: /points
    Note over N,P: on the way to the waypoints
    N->>C: the next waypoint, every 50 ms, on the serial line
    C->>P: 1 ms later
    P->>C: position, attitude and status, at PX4's own rates
    C->>N: 1 ms later
```

- The machine of the flight controller steps the physics: a sample of its fastest chip is one step.
- A computer that reaches the end of its 1 ms first waits for the other. What was sent on the serial line is handed over
  then, so its arrival does not depend on the threads of the host.

# Run it, with Gazebo

Checked on macOS (Apple silicon) and on Ubuntu 24.04 in WSL2 (x86-64). Everything is in [`examples/px4-lidar`](../examples/px4-lidar).

Needed: a C and C++ compiler (macOS: Xcode's command line tools), CMake 3.22 or later, git, Python 3, libyaml (`brew install libyaml`; Ubuntu: `libyaml-dev`),
[pixi](https://pixi.sh), and the Hakoniwa core at `/usr/local/hakoniwa`, as for
[athrill-device's Gazebo guide](https://github.com/hakoniwalab/athrill-device/blob/main/board/gazebo/README.md). pixi brings
Gazebo itself (about 2 GB). Docker and ROS 2 are not needed: they are inside the Linux image.

## 1. Sources

All side by side in one directory, at the commits of `versions.txt`:

```bash
mkdir -p "$HOME/px4-lidar" && cd "$HOME/px4-lidar"
git clone https://github.com/toppers/athrill.git
grep -v '^#' athrill/examples/px4-lidar/versions.txt | while read -r name url commit; do
  git clone "$url" "$name" && git -C "$name" checkout -q "$commit"
done
```

## 2. Firmware

PX4 for the Pixhawk 4, v1.17.0 as PX4 builds it, and the Linux image with ROS 2 and the two nodes:

```bash
cd "$HOME/px4-lidar"
curl -LO https://github.com/hakoniwalab/athrill-target-stm32/releases/download/v1.1.0/px4_fmu-v5_default.elf
curl -LO https://github.com/hakoniwalab/athrill-target-armv8a/releases/download/px4-lidar-demo-1/linux-px4-lidar.elf
echo "f8a78a13f3a545305cce45eeef677e4d436325ee6a6065b1753c387283f3d05e  px4_fmu-v5_default.elf
a55925d3c32de820234ed7e9d1b92bfbff2c088cfc084d104b2bb16580c3e901  linux-px4-lidar.elf" | shasum -a 256 -c
```

To build the Linux image yourself: [`linux/build-image.sh`](../examples/px4-lidar/linux/build-image.sh).

## 3. Build

The two computers and the serial line between them:

```bash
cd "$HOME/px4-lidar"
cmake -S athrill-target-stm32 -B build-stm32 -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON \
  -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON -DATHRILL_ENABLE_MULTI_INSTANCE=ON
cmake --build build-stm32 --parallel
cmake -S athrill-target-armv8a -B build-armv8a -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON \
  -DATHRILL_ENABLE_MULTI_INSTANCE=ON -DATHRILL_BUILD_CPU_MODULE=ON
cmake --build build-armv8a --parallel
cmake -S athrill-device -B build-device -DCMAKE_BUILD_TYPE=Release
cmake --build build-device --parallel --target athrill_device_bus
```

Gazebo with its sensors and its LiDAR:

```bash
cd "$HOME/px4-lidar/athrill-device/board/gazebo"
pixi install
pixi run cmake -S ../common -B "$HOME/px4-lidar/build-gz" -DCMAKE_BUILD_TYPE=Release \
  -DATHRILL_ADDRESS_WIDTH=32 -DHAKO_SENSOR_DEVICE_BUILD_GAZEBO=ON \
  -DHAKONIWA_SENSOR_ADAPTER_GAZEBO_DIR="$HOME/px4-lidar/hakoniwa-sensor-adapter-gazebo" \
  -DCMAKE_PREFIX_PATH="$PWD/.pixi/envs/default;/usr/local/hakoniwa"
pixi run cmake --build "$HOME/px4-lidar/build-gz" --target hako_sensor_device_gz --parallel
```

## 4. Fly

```bash
cd "$HOME/px4-lidar/athrill-device/board/gazebo"
env -u DYLD_LIBRARY_PATH pixi run "$HOME/px4-lidar/athrill/examples/px4-lidar/run.sh" "$HOME/px4-lidar"
```

The first run also makes PX4's SD card with the vehicle's parameters. The flight is 82 s of simulated time. It ends with the
packets that the LiDAR sent, the eight stops and `PASS`:

```text
LIDAR3D: 819 scans, 32760 packets, missed 0, digest 6050d7fed837148c
32.667451 stop 0 reached: north 2.66 east -0.01 height 1.96
36.068691 stop 1 reached: north 7.63 east -0.00 height 1.82
40.722293 stop 2 reached: north 10.40 east -4.65 height 2.83
46.319239 stop 3 reached: north 2.38 east -7.49 height 2.07
51.718939 stop 4 reached: north -5.65 east -6.11 height 2.88
57.966313 stop 5 reached: north -7.04 east 4.61 height 1.86
63.966934 stop 6 reached: north 1.65 east 7.02 height 3.33
69.122472 stop 7 reached: north 0.22 east 0.32 height 2.55
69.122554 PASS: 8 stops
```

The records are in `px4-lidar-run`: `linux.txt` and `px4.txt` are the consoles of the two computers. The lines `cloud` in
`linux.txt` are the points that the node on Linux received.

## What can be changed

| File in `examples/px4-lidar` | What |
|---|---|
| `world.json.in` | the walls, the gate and the pillars |
| `sensors/sensors.json`, `sensors/*.json` | which implementation each sensor has, its noise and rate; the LiDAR's directions, range and place |
| `buses.json` | the serial line: its delay |
| `linux/commands.txt`, `px4/start.nsh` | what is typed on the two consoles at the start |
| `linux/board.dts`, `px4/board.overlay` | the devices of the two boards |
| `ros2/` | the two nodes. A change needs a new image: `linux/build-image.sh` |

The network model of the LiDAR sends what VLP-16 packets can hold: 16 rings, and a number of directions that is a multiple
of 24.

# Performance

How long the 82 s of the flight above take, everything included: both computers, the physics, the sensors and the LiDAR.
More than 1.0x is faster than real time.

On a Mac:

| Physics and sensors | LiDAR | Real time of three flights | Median |
|---|---|---|---|
| Gazebo, with Gazebo's sensors and LiDAR | with | 100.9, 96.2, 95.5 s | 0.85x |
| | without | 74.8, 76.6, 75.2 s | 1.09x |
| Hakoniwa Drone (MuJoCo), with the sensors of Drone PRO and the LiDAR of Sensor PRO | with | 60.1, 58.2, 57.9 s | 1.41x |
| | without | 57.8, 57.7, 58.7 s | 1.42x |

All twelve flights reached the eight stops, and no packet of the LiDAR was lost. The LiDAR adds about 21 s to a flight with
Gazebo, and nothing beyond the spread of the runs with Hakoniwa Drone. Without the LiDAR, both computers, the world and the
route are the same.

On a Windows notebook, in WSL2:

| Physics and sensors | LiDAR | Real time of three flights | Median |
|---|---|---|---|
| Gazebo, with Gazebo's sensors and LiDAR | with | 202, 199, 200 s | 0.41x |

The three flights reached the eight stops without a lost packet, and their records were identical. Only this row was
measured there. Why it takes twice as long as on the Mac was not examined.

## Conditions

| | Mac | Windows notebook |
|---|---|---|
| Computer | Apple M2 Pro (8 performance and 4 efficiency cores), 32 GB | Intel Core Ultra 7 155H (16 cores, 22 threads), 64 GB, on mains power, power plan "High performance" |
| System | macOS 27.2.1 | Windows 11 Pro 26H2, WSL 2.4.13 with 22 threads and 31 GiB, kernel 5.15.167.4, Ubuntu 24.04.4 |
| Compiler, Release builds | Apple clang 21.0.0 | GCC 13.3.0 |
| Simulators | Gazebo gz-sim 10.5.0, MuJoCo 4.2.0 | Gazebo gz-sim 10.5.0 |

The same on both:

| | |
|---|---|
| Guests | PX4 v1.17.0 (`px4_fmu-v5_default`), Linux 6.12.123 with ROS 2 Jazzy, one core each; JIT on |
| Physics | a step of 0.5 ms; the ground and seven boxes |
| LiDAR | 960 directions x 16 rings, 10 scans a second, noise of 3 cm; the rays are cast by one thread of the CPU |
| Procedure | one flight at a time, no other heavy work on the computer. On the Mac the two physics in turn; two flights without the LiDAR had other work beside them and were repeated |

## How to read it

- It is not a comparison of Gazebo and MuJoCo alone: the vehicle models differ (PX4's `x500` in Gazebo, Hakoniwa's own in
  the other), and so do the sensors. How exact the values are was not compared.
- Gazebo is stepped inside the process of Athrill. Gazebo's LiDAR on a GPU was not measured.
- One computer of each kind. Compare only the times of the same computer.
- Hakoniwa Drone's rows use commercial parts, and a link that is not public yet. The steps above are for Gazebo only.
- With Gazebo, a world with a LiDAR and obstacles does not always give the same record: on the Mac, one of the three
  flights with the LiDAR had another record ([limits of the Gazebo link](https://github.com/hakoniwalab/athrill-device/blob/main/board/gazebo/README.md)).
  The three without it were identical, and so were those with Hakoniwa Drone.
