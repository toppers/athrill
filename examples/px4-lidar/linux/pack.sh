# In the toolchain container (build-image.sh): the root file system, the Devicetree and the kernel into one file
set -e
DTC=/b/o/scripts/dtc/dtc; CC=aarch64-linux-gnu-gcc
sed -e 's# /test/init # /linux/init #' -e 's# /out/busybox # /test/linux/build/busybox #' /test/linux/root.list > /tmp/root.list
(cd root
 find . -mindepth 1 -type d | sort | sed 's#^\.##; s#.*#dir & 0755 0 0#'
 find . -type f | sort | sed 's#^\.##; s#.*#file & /work/root& 0755 0 0#') >> /tmp/root.list
/b/o/usr/gen_init_cpio -t 1767225600 /tmp/root.list > /tmp/rootfs.cpio
END=$(printf '0x%x' $((0x48000000 + $(stat -c %s /tmp/rootfs.cpio))))
sed "s/linux,initrd-end = .*/linux,initrd-end = <0 $END>;/" /linux/board.dts > /tmp/board.dts
$DTC -q -I dts -O dtb -o /tmp/board.dtb /tmp/board.dts
$CC -nostdlib -static -Wl,--build-id=none -Wl,--defsym=RAM=0x40000000 -DDEVICETREE='"/tmp/board.dtb"' -DROOTFS='"/tmp/rootfs.cpio"' \
	-DUART=0x09000000 -Wl,--no-warn-rwx-segments -Wa,-I/test/linux/build -T /test/linux/boot.ld -o linux.elf \
	/test/interrupt/firmware.S /test/linux/boot.S
