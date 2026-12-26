# ROS 2 with what the image of Linux and swap-node.sh need beside it:
#   docker build --platform linux/arm64 -t athrill-px4-lidar linux/
FROM ros:jazzy
RUN apt-get update && apt-get install -y --no-install-recommends openssh-server openssh-client e2fsprogs && rm -rf /var/lib/apt/lists/*
