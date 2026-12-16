# WSL 2 on Gunyah

Run from an elevated Windows terminal on the test machine.

```cmd
wsl.exe -d Ubuntu --cd /
```

The Microsoft WSL client uses the rebuilt `WslService`. The service selects
Gunyah for `ext4.vhdx` in `C:\Program Files\WSL\Gunyah`, its `Distro`
subdirectory, and the 32-hex-digit directories under `Gunyah\Distros`. The VM runs one ARM64 distribution at a time with 4 GiB of RAM
and 4 vCPUs. Run `wsl.exe --shutdown` before switching distributions.
Windows drive mounts, Windows executable interop, and WSLg are disabled.

The guest uses VirtIO Ethernet with DHCP through the host TAP adapter.
Share the Windows uplink with that adapter using Internet Connection
Sharing. WSL synchronizes the guest clock from Windows when the VM boots.
Read the Gunyah Resource Manager's device-tree node from the guest with
`tr '\000' '\n' < /proc/device-tree/hypervisor/compatible`.

## Build

Build the VMM with `./build.sh` in `qemu-gunyah/Windows`. Clone
[microsoft/WSL](https://github.com/microsoft/WSL), check out
`726e0da9f555fe8d051c2cd8e959e2b20404b56c`, and apply
[`gunyah.patch`](gunyah.patch). In Windows with Visual Studio, its LLVM
components, and the Windows SDK installed, build the ARM64 service and initrd.

```cmd
cmake -S . -B out -A arm64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS=/utf-8 -DPACKAGE_VERSION=3.0.5.1 -DWSL_NUGET_PACKAGE_VERSION=3.0.5
cmake --build out --config Release --target wslservice initramfs
```

Use the [Microsoft WSL kernel](https://github.com/microsoft/WSL2-Linux-Kernel/tree/linux-msft-wsl-6.18.58.1)
tag `linux-msft-wsl-6.18.58.1`. Starting from
`arch/arm64/configs/config-wsl-arm64`, build `arch/arm64/boot/Image` with
`CONFIG_DMA_RESTRICTED_POOL=y` and `CONFIG_VIRTIO_VSOCKETS=y`. Name the
image `kernel` when copying it to Windows.

To enable `.wsl` installation, prepare an initramfs overlay with the ARM64
`bsdtar` from the WSL MSI's `tools` directory and Linux filesystem tools
from an ARM64 Ubuntu root filesystem. Run the following in Linux with
`rootfs` set to the extracted Ubuntu filesystem, `bsdtar` set to the
absolute path of the MSI binary, `base_initrd` set to the absolute path
of the rebuilt WSL initrd, and `busybox` set to the absolute path of the
static ARM64 BusyBox binary from Ubuntu's `busybox-static` package.

```bash
overlay=$(mktemp -d)
mkdir -p "$overlay"/{bin,etc,usr/bin,usr/sbin,lib/aarch64-linux-gnu}
cp -L "$rootfs/usr/bin/dash" "$overlay/bin/sh"
cp -L "$rootfs/usr/sbin/mkfs.ext4" "$overlay/usr/sbin/mkfs.ext4"
cp -L "$rootfs/usr/lib/aarch64-linux-gnu"/{libext2fs.so.2,libcom_err.so.2,libblkid.so.1,libuuid.so.1,libe2p.so.2,libc.so.6} "$overlay/lib/aarch64-linux-gnu/"
cp -L "$rootfs/usr/lib/ld-linux-aarch64.so.1" "$overlay/lib/"
cp "$rootfs/etc/mke2fs.conf" "$overlay/etc/"
install -m 755 "$bsdtar" "$overlay/usr/bin/bsdtar"
install -m 755 "$busybox" "$overlay/usr/bin/busybox"
install -m 755 /mnt/c/DESIGN/WoA/src/qcom-gh/app/wsl/gunyah-dhcp "$overlay/usr/sbin/gunyah-dhcp"
cp "$base_initrd" initrd.img
(cd "$overlay" && find . -print0 | cpio --null -o -H newc --owner 0:0) >> initrd.img
rm -r "$overlay"
```

Generate `guest.dtb` with the size of the final `initrd.img`.

```bash
python3 tools/mkdtb.py guest.dtb --mem-size 0x100000000 --dma-size 0x10000000 --vcpus 4 --initrd initrd.img --disk --net --vsock --append 'WSL_ROOT_INIT=1 WSL_GUNYAH=1 panic=-1 initcall_blacklist=hyperv_init'
```

## Install

Install the [Microsoft ARM64 WSL 3.0.5 MSI](https://github.com/microsoft/WSL/releases/tag/3.0.5)
and the signed `qcom-gh` driver on the target. Create a `Gunyah` subdirectory in `C:\Program Files\WSL` with
write access restricted to Administrators and SYSTEM. Place the VMM,
`kernel`, `initrd.img`, `guest.dtb`, and a writable ARM64 Ubuntu
`ext4.vhdx` in that directory.

Run `wsl.exe --shutdown` and stop `WslService`. When the service reaches
`STOPPED`, back up the original `wslservice.exe` from the WSL install
directory and copy the rebuilt executable to that path. Start `WslService`
and register the disk using an elevated Windows terminal.

```cmd
wsl.exe --import-in-place Ubuntu "C:\Program Files\WSL\Gunyah\ext4.vhdx"
```

Build Emulation with `build.cmd emulation-app` in the WoA checkout. Copy
the complete contents of `out/app/emulation` to the target and run
`Emulation.exe`. Choose an ARM64 `.wsl` file, enter a distribution name,
and select Install. Emulation installs via Microsoft's WSL client and
lists Gunyah distributions for interactive launch.

For a distribution without Windows interop, set `enabled=false` and
`appendWindowsPath=false` in the `[interop]` section of `/etc/wsl.conf`.
The service writes the guest console to `Gunyah\vmm.log`.
