case "${PKEXEC_UID:-}" in ''|*[!0-9]*) exit 1;; esac
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
test -c /dev/uinput || modprobe uinput
file="/etc/udev/rules.d/71-woa-usb-$PKEXEC_UID.rules"
cat > "$file" <<RULES
SUBSYSTEM=="misc", KERNEL=="uinput", RUN+="/usr/bin/setfacl -m u:$PKEXEC_UID:rw /dev/uinput"
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="22d9", ATTR{idProduct}=="8750", RUN+="/usr/bin/setfacl -m u:$PKEXEC_UID:rw %N"
RULES
udevadm control --reload-rules
udevadm trigger --settle --action=change --subsystem-match=misc --sysname-match=uinput
udevadm trigger --settle --action=change --subsystem-match=usb --attr-match=idVendor=22d9 --attr-match=idProduct=8750
