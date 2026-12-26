# In the toolchain container (build-image.sh): the kernel of athrill-target-armv8a with the options of kernel.config
set -e
export KBUILD_BUILD_TIMESTAMP="2026-01-01 00:00:00 UTC" KBUILD_BUILD_USER=athrill KBUILD_BUILD_HOST=athrill KBUILD_BUILD_VERSION=1
C=aarch64-linux-gnu-; O=/b/px4-lidar; mkdir -p $O
cat /test/linux/linux.config /linux/kernel.config > /tmp/config
m="make -C /b/linux O=$O ARCH=arm64 CROSS_COMPILE=$C HOSTCC=${C}gcc"
$m KCONFIG_ALLCONFIG=/tmp/config allnoconfig > /dev/null
grep '^CONFIG_' /tmp/config | while read -r line; do grep -qxF "$line" $O/.config || { echo "not accepted: $line"; exit 1; }; done
$m -j"${JOBS:-4}" Image > /tmp/log 2>&1 || { tail -30 /tmp/log; exit 1; }
cp $O/arch/arm64/boot/Image /work/Image
