#!/bin/bash
# Try the launcher and apps in a window on this PC, with a real controller.
#
#   bash run.sh                                   use every controller that is plugged in
#   bash run.sh --fullscreen
#   bash run.sh --list                            show connected controllers
#   bash run.sh --controller /dev/input/event17   choose one (repeat for more)
#
# Works on a copy: nothing on this PC or on the apps drive is changed, and anything
# made in the virtual machine is discarded when it closes. No sudo needed.
set -euo pipefail
die() { printf '\n%s\n' "$*" >&2; exit 1; }
HERE=$(cd "$(dirname "$0")" && pwd)
DRIVE=$(cd "$HERE/../.." && pwd)
WORK=${XDG_CACHE_HOME:-$HOME/.cache}/pi-launcher-vm
PADS=() FULL=off LIST=no EXTRA=()

while [ $# -gt 0 ]; do
    case $1 in
        --fullscreen) FULL=on; shift ;;
        --list) LIST=yes; shift ;;
        --controller) [ $# -ge 2 ] || die "--controller needs a device such as /dev/input/event17"; PADS+=("$2"); shift 2 ;;
        --) shift; EXTRA=("$@"); break ;;            # anything after -- goes to QEMU
        *) sed -n '2,10s/^# \{0,1\}//p' "$0"; exit 2 ;;
    esac
done

pads() {
    local e
    for e in /dev/input/event*; do
        if udevadm info -q property "$e" | grep -qx ID_INPUT_JOYSTICK=1; then
            printf '%s\t%s\n' "$e" "$(cat "/sys/class/input/${e##*/}/device/name")"
        fi
    done
}
if [ "$LIST" = yes ]; then FOUND=$(pads); echo "${FOUND:-No controller found.}"; exit; fi

for c in qemu-system-x86_64 gcc bsdtar zstd mkfs.exfat modprobe; do
    command -v "$c" >/dev/null || die "Missing program: $c"
done
KERNEL=/lib/modules/$(uname -r)/vmlinuz
[ -r "$KERNEL" ] || die "The running kernel's files are gone, usually after a system update. Restart this PC and try again."
[ -w /dev/kvm ] || die "/dev/kvm is not available. Turn on virtualization in this PC's BIOS settings."

[ ${#PADS[@]} -gt 0 ] || mapfile -t PADS < <(pads | cut -f 1)
INPUT=()
for p in "${PADS[@]}"; do
    [ -r "$p" ] && [ -w "$p" ] || die "No permission to use $p. Unplug the controller, plug it back in, and try again."
    echo "Controller: $(cat "/sys/class/input/${p##*/}/device/name") ($p)"
    INPUT+=(-device "virtio-input-host-pci,evdev=$p")
done
[ ${#PADS[@]} -gt 0 ] ||
    echo "No controller found. Connect one first; the keyboard (arrows, Enter, F1) works in the launcher only."

RUNTIME=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
if [ -S "$RUNTIME/pipewire-0" ]; then SOUND=pipewire
elif [ -S "$RUNTIME/pulse/native" ]; then SOUND=pa
else SOUND=none; echo "No sound server found, so there will be no sound."; fi
SOUND=${VM_AUDIO:-$SOUND}

mkdir -p "$WORK"
exec 9> "$WORK/lock"
flock -n 9 || die "The virtual machine is already running."
rm -rf "$WORK/share" "$WORK/boot"
mkdir -p "$WORK/share/drive/launcher/bin" "$WORK"/boot/{mods,proc,sys,dev,new,low,up}

echo "Building PC versions of the launcher and its apps..."
S=$WORK/share/drive
cp -r "$DRIVE/apps" "$S/"
cp "$DRIVE/launcher/install.sh" "$S/launcher/"
(cd "$DRIVE/launcher/src" && CC=gcc OUT="$S/launcher/bin/pi-launcher" sh build.sh >/dev/null 2>"$WORK/build.log") ||
    { cat "$WORK/build.log" >&2; die "The launcher did not build."; }
for b in "$DRIVE"/apps/*/src/build.sh; do            # apps that come with their source
    [ -f "$b" ] || continue
    a=$(basename "$(dirname "$(dirname "$b")")")
    CC=gcc OUT="$S/apps/$a/$a" sh "$b" >/dev/null 2>"$WORK/build.log" || { cat "$WORK/build.log" >&2; die "$a did not build."; }
done
cp "$HERE/setup.sh" "$WORK/share/"

gcc -static -O1 -w -o "$WORK/boot/init" "$HERE/init.c"
i=0
for m in virtio_pci 9pnet_virtio 9p overlay exfat uas usb-storage nls_utf8; do
    modprobe --show-depends "$m" 2>/dev/null || true
done | awk '$1 == "insmod" && !seen[$2]++ {print $2}' | while read -r f; do
    i=$((i + 1)); b=${f##*/}; out=$WORK/boot/mods/$(printf %03d $i)-${b%%.ko*}.ko
    case $f in *.zst) zstd -dqf "$f" -o "$out" ;; *.xz) xz -dc "$f" > "$out" ;; *.gz) gzip -dc "$f" > "$out" ;; *) cp "$f" "$out" ;; esac
done
(cd "$WORK/boot" && find . | bsdtar --format=newc -cf "$WORK/boot.img" --no-recursion -T - --uid 0 --gid 0)
rm -f "$WORK/usb.img"
truncate -s "$(( $(du -sm "$S" | cut -f 1) * 2 + 256 ))M" "$WORK/usb.img"
mkfs.exfat "$WORK/usb.img" >/dev/null

echo "Starting. Close the window, or choose Start > Shut down, to finish."
qemu-system-x86_64 -name "Orange Pi launcher test" -enable-kvm -cpu host -m 3072 -smp 4 -nic none \
    -display "gtk,zoom-to-fit=on,show-menubar=off,full-screen=$FULL" -vga none -device bochs-display,xres=1920,yres=1080,vgamem=64M \
    -kernel "$KERNEL" -initrd "$WORK/boot.img" -append "console=ttyS0 quiet rdinit=/init systemd.show_status=0" \
    -virtfs local,path=/,mount_tag=root,security_model=none,readonly=on,multidevs=remap \
    -virtfs "local,path=$WORK/share,mount_tag=share,security_model=none,readonly=on" \
    -device qemu-xhci,id=xhci -drive "if=none,id=stick,format=raw,file=$WORK/usb.img" -device usb-storage,drive=stick,bus=xhci.0 \
    -audiodev "$SOUND,id=snd" -device intel-hda -device hda-output,audiodev=snd,mixer=off \
    "${INPUT[@]}" -serial "file:$WORK/boot.log" -no-reboot "${EXTRA[@]}"
grep -aq "INSTALL EXIT 0" "$WORK/boot.log" || die "The launcher did not install in the virtual machine. Details: $WORK/boot.log"
