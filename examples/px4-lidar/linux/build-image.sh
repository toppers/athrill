#!/bin/sh
# Builds the Linux image of this example, linux.elf. Not needed to run it: the image is in the release of
# athrill-target-armv8a.
#   build-image.sh <athrill-target-armv8a> <directory for the sources and the result>
# Before, in athrill-target-armv8a (docs/testing.md, "Linux"): docker build -t athrill-armv8a-toolchain docker/,
# test/linux/fetch.sh, test/linux/build.sh; and linux/Dockerfile here. ROS_IMAGE is another Docker image like that one.
set -e
[ $# = 2 ] || { echo "usage: $0 <athrill-target-armv8a> <work directory>"; exit 1; }
HERE=$(cd "$(dirname "$0")/.." && pwd); TARGET=$(cd "$1" && pwd); mkdir -p "$2"; WORK=$(cd "$2" && pwd)
ROS_IMAGE=${ROS_IMAGE:-athrill-px4-lidar}
[ -f "$TARGET/test/linux/build/Image" ] || { echo "missing: $TARGET/test/linux/build/Image (see the first lines of this file)"; exit 1; }
grep -v '^#' "$HERE/linux/versions.txt" | while read -r name url commit; do
  [ -d "$WORK/src/$name" ] && continue
  git init -q "$WORK/src/$name"
  git -C "$WORK/src/$name" fetch -q --depth 1 "$url" "$commit"
  git -C "$WORK/src/$name" checkout -q FETCH_HEAD
done
docker run --rm --platform linux/arm64 --network none -v "$HERE:/example:ro" -v "$WORK:/work" --entrypoint bash "$ROS_IMAGE" /example/linux/build-ros.sh
docker run --rm --network none -v athrill-armv8a-linux:/b -v "$TARGET/test:/test:ro" -v "$HERE/linux:/linux:ro" -v "$WORK:/work" \
  athrill-armv8a-toolchain sh /linux/build-kernel.sh
docker run --rm --network none -v athrill-armv8a-linux:/b:ro -v "$TARGET/test:/test:ro" -v "$HERE/linux:/linux:ro" -v "$WORK:/work" \
  -w /work athrill-armv8a-toolchain sh /linux/pack.sh
ls -l "$WORK/linux.elf"
