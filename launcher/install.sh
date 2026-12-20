#!/bin/bash
# Installs the launcher so the Orange Pi boots straight into it. Needs no internet.
#
#   On the Pi:                     sudo bash install.sh
#   On a PC, onto the Pi's card:   sudo bash install.sh --root /path/to/mounted/card
#   To undo:                       add --uninstall
set -euo pipefail

ROOT="" RUN_USER="" UNINSTALL=no
DEST=/opt/pi-launcher
MNT=/media/launcher

die()  { printf '\nERROR: %s\n' "$*" >&2; exit 1; }
warn() { printf '\nWARNING: %s\n' "$*" >&2; WARNED=yes; }
WARNED=no

while [ $# -gt 0 ]; do
    case $1 in
        --root) [ $# -ge 2 ] || die "--root needs a folder"; ROOT=$2; shift 2 ;;
        --user) [ $# -ge 2 ] || die "--user needs a name"; RUN_USER=$2; shift 2 ;;
        --uninstall) UNINSTALL=yes; shift ;;
        *) sed -n '2,7s/^# \{0,1\}//p' "$0"; exit 2 ;;
    esac
done

[ "$(id -u)" = 0 ] || die "Run this with sudo: sudo bash $0"
HERE=$(cd "$(dirname "$0")" && pwd)

if [ -n "$ROOT" ]; then
    ROOT=$(cd "$ROOT" && pwd) || die "Folder not found"
    [ "$ROOT" != / ] || die "--root is for the Pi's card, not this computer's own system."
    [ -f "$ROOT/etc/passwd" ] && [ -d "$ROOT/etc/systemd" ] ||
        die "$ROOT does not look like the Pi's system. Pick the card partition that contains etc, home and usr."
fi
# Whichever way we run, this must be the Pi's ARM64 system and not the PC.
ls "$ROOT"/lib/ld-linux-aarch64.so.1 "$ROOT"/usr/lib/ld-linux-aarch64.so.1 >/dev/null 2>&1 ||
    ls "$ROOT"/usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1 >/dev/null 2>&1 ||
    die "${ROOT:-This computer} is not an ARM64 Linux system, so it is not the Orange Pi. Nothing was changed."

sysctl_() { if [ -n "$ROOT" ]; then systemctl --root="$ROOT" "$@"; else systemctl "$@"; fi; }
STATE=$ROOT$DEST/state

if [ "$UNINSTALL" = yes ]; then
    [ -d "$ROOT$DEST" ] || die "The launcher is not installed."
    sysctl_ disable pi-launcher.service media-launcher.mount 2>/dev/null || true
    PREV_TARGET=graphical.target GETTY=yes
    [ -f "$STATE/previous" ] && . "$STATE/previous"
    sysctl_ set-default "$PREV_TARGET"
    [ "$GETTY" = yes ] && sysctl_ enable getty@tty1.service
    if [ -f "$STATE/Xwrapper.config" ]; then cp "$STATE/Xwrapper.config" "$ROOT/etc/X11/Xwrapper.config"
    elif [ -f "$STATE/no-xwrapper" ]; then rm -f "$ROOT/etc/X11/Xwrapper.config"; fi
    rm -f "$ROOT/etc/systemd/system/pi-launcher.service" "$ROOT/etc/systemd/system/media-launcher.mount" \
          "$ROOT/etc/pam.d/pi-launcher" "$ROOT/etc/sudoers.d/pi-launcher"
    rm -f "$ROOT$DEST/pi-launcher" "$STATE"/*
    rmdir "$STATE" "$ROOT$DEST"
    [ -n "$ROOT" ] || systemctl daemon-reload
    echo "Removed. The Pi will start the way it did before. Your apps were not touched."
    exit 0
fi

# ---- the drive this script is on ----
[ -f "$HERE/bin/pi-launcher" ] || die "bin/pi-launcher is missing. Run this script from the USB drive."
[ -d "$HERE/../apps" ] || die "There is no apps folder next to the launcher folder."
DEV=$(findmnt -no SOURCE -T "$HERE")
DRIVE_TOP=$(findmnt -no TARGET -T "$HERE")
[ "$DRIVE_TOP" = "$(cd "$HERE/.." && pwd)" ] ||
    die "The launcher and apps folders must be at the top level of the USB drive (found them in $(cd "$HERE/.." && pwd))."
UUID=$(blkid -o value -s UUID "$DEV" || true)
FSTYPE=$(blkid -o value -s TYPE "$DEV" || true)
[ -n "$UUID" ] && [ -n "$FSTYPE" ] || die "Could not identify the drive $DEV."

# ---- the account apps will run as ----
user_field() { awk -F: -v u="$1" -v n="$2" '$1 == u {print $n}' "$ROOT/etc/passwd"; }
if [ -z "$RUN_USER" ]; then
    for u in "$([ -z "$ROOT" ] && echo "${SUDO_USER:-}")" orangepi "$(awk -F: '$3 == 1000 {print $1}' "$ROOT/etc/passwd")"; do
        if [ -n "$u" ] && [ "$u" != root ] && [ -n "$(user_field "$u" 3)" ]; then RUN_USER=$u; break; fi
    done
fi
[ -n "$RUN_USER" ] || die "No normal user account found. Name one with --user."
USER_ID=$(user_field "$RUN_USER" 3) GROUP_ID=$(user_field "$RUN_USER" 4)
[ -n "$USER_ID" ] || die "There is no user called $RUN_USER."
GROUPS_FOUND=""
for g in video render input audio tty; do
    grep -q "^$g:" "$ROOT/etc/group" && GROUPS_FOUND="$GROUPS_FOUND $g"
done

# ---- what the Pi's kernel supports ----
has_module() {
    local k found=no
    for k in "$ROOT"/lib/modules/*/; do
        [ -f "$k/modules.builtin" ] || continue
        found=yes
        grep -hqsE "/$1\.ko" "$k/modules.builtin" "$k/modules.dep" && return 0
    done
    [ "$found" = no ]          # cannot tell: say nothing rather than raise a false alarm
}
MOUNT_TYPE=$FSTYPE
case $FSTYPE in
    vfat)  OPTS="uid=$USER_ID,gid=$GROUP_ID,umask=022,utf8,flush,noatime" ;;
    exfat) OPTS="uid=$USER_ID,gid=$GROUP_ID,umask=022,noatime"
           if ! has_module exfat; then
               if [ -x "$ROOT/sbin/mount.exfat-fuse" ] || [ -x "$ROOT/usr/sbin/mount.exfat-fuse" ]; then
                   MOUNT_TYPE=exfat-fuse OPTS="$OPTS,allow_other"
               else
                   die "This Pi's system cannot read exFAT drives, which is how this USB drive is formatted.
Nothing was changed. Either use an Orange Pi image with the Linux 5.10 kernel, or copy the files off,
reformat the drive as FAT32 or ext4, copy them back and run this again. See the README."
               fi
           fi ;;
    ext*|btrfs|xfs|f2fs) OPTS="noatime" ;;
    *) die "The drive is formatted as $FSTYPE. Use exFAT, FAT32 or ext4." ;;
esac
has_module xpad ||
    warn "This Pi's system has no driver for Xbox-type gamepads (xpad). Many USB pads pretend to be one.
         If yours does nothing, use an Orange Pi image with the Linux 5.10 kernel, or switch the pad to
         its D-input / PC / Switch mode if it has one."
XORG=no
[ -x "$ROOT/usr/bin/Xorg" ] || [ -x "$ROOT/usr/lib/xorg/Xorg" ] && XORG=yes
[ "$XORG" = yes ] ||
    warn "Xorg is not on this Pi, so apps that open a normal window will not run. Use a desktop image if you need them."

# ---- remember how things were, once ----
mkdir -p "$STATE"
if [ ! -f "$STATE/previous" ]; then
    PREV=$(sysctl_ get-default 2>/dev/null || echo graphical.target)
    if sysctl_ is-enabled getty@tty1.service >/dev/null 2>&1; then G=yes; else G=no; fi
    if [ -f "$ROOT/etc/X11/Xwrapper.config" ]; then cp "$ROOT/etc/X11/Xwrapper.config" "$STATE/"
    else : > "$STATE/no-xwrapper"; fi
    printf 'PREV_TARGET=%s\nGETTY=%s\n' "$PREV" "$G" > "$STATE/previous"
fi

# ---- install ----
install -m 755 "$HERE/bin/pi-launcher" "$ROOT$DEST/pi-launcher.new"
mv "$ROOT$DEST/pi-launcher.new" "$ROOT$DEST/pi-launcher"
mkdir -p "$ROOT$MNT" "$ROOT/etc/sudoers.d" "$ROOT/etc/pam.d" "$ROOT/etc/systemd/system"

# /dev/disk/by-uuid/XXXX-XXXX as systemd spells it
DEV_UNIT="dev-disk-by\\x2duuid-$(printf %s "$UUID" | sed 's/-/\\x2d/g').device"

cat > "$ROOT/etc/systemd/system/media-launcher.mount" <<EOF
[Unit]
Description=USB drive with the launcher's apps

[Mount]
What=/dev/disk/by-uuid/$UUID
Where=$MNT
Type=$MOUNT_TYPE
Options=$OPTS

# Mounts whenever this drive appears, at power-on or later
[Install]
WantedBy=$DEV_UNIT
EOF

cat > "$ROOT/etc/systemd/system/pi-launcher.service" <<EOF
[Unit]
Description=Gamepad app launcher
After=systemd-user-sessions.service systemd-logind.service plymouth-quit.service getty@tty1.service
Wants=systemd-logind.service
Conflicts=getty@tty1.service display-manager.service
StartLimitIntervalSec=0

[Service]
ExecStartPre=-+/bin/sh -c 'command -v plymouth >/dev/null && plymouth quit'
ExecStart=$DEST/pi-launcher $MNT
User=$RUN_USER
SupplementaryGroups=$GROUPS_FOUND
WorkingDirectory=~
PAMName=pi-launcher
TTYPath=/dev/tty1
StandardInput=tty-force
StandardOutput=journal
StandardError=journal
TTYReset=yes
TTYVHangup=yes
UtmpIdentifier=tty1
UtmpMode=user
Restart=always
RestartSec=1
TimeoutStopSec=10

[Install]
WantedBy=multi-user.target
EOF

cat > "$ROOT/etc/pam.d/pi-launcher" <<'EOF'
auth      required  pam_permit.so
account   required  pam_permit.so
session   required  pam_unix.so
session   required  pam_loginuid.so
-session  optional  pam_systemd.so class=user type=tty
EOF

# Lets the launcher's power menu work, and nothing else
printf '%s ALL=(root) NOPASSWD: /usr/bin/systemctl poweroff, /usr/bin/systemctl reboot\n' "$RUN_USER" \
    > "$ROOT/etc/sudoers.d/pi-launcher"
chmod 440 "$ROOT/etc/sudoers.d/pi-launcher"

if [ -d "$ROOT/etc/X11" ]; then       # lets the launcher start Xorg for apps that need it
    printf 'allowed_users=anybody\nneeds_root_rights=yes\n' > "$ROOT/etc/X11/Xwrapper.config"
fi

[ -n "$ROOT" ] || systemctl daemon-reload
sysctl_ enable media-launcher.mount pi-launcher.service
sysctl_ disable getty@tty1.service 2>/dev/null || true
sysctl_ set-default multi-user.target         # skips the desktop
sync

echo
echo "Installed. Apps run as \"$RUN_USER\", from the drive with ID $UUID."
if [ -z "$ROOT" ]; then
    echo; echo "Apps on the drive now:"
    "$DEST/pi-launcher" "$HERE/.." --list || true
    echo; echo "Restart to begin:  sudo reboot"
else
    echo "Unmount the card, put it in the Pi, plug in this USB drive and a gamepad, and power on."
fi
[ "$WARNED" = no ] || echo "Please read the warnings above first."
