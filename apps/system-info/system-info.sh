#!/bin/sh
# A minimal text app. The launcher closes it when Select + Start is held.
while :; do
    printf '\033[2J\033[H\n\n'
    printf '    SYSTEM INFO\n\n'
    . /etc/os-release
    printf '    System       %s\n' "$PRETTY_NAME"
    printf '    Kernel       %s\n' "$(uname -r)"
    [ -r /proc/device-tree/model ] && printf '    Board        %s\n' "$(tr -d '\0' < /proc/device-tree/model)"
    [ -r /sys/class/thermal/thermal_zone0/temp ] &&
        printf '    Temperature  %s C\n' "$(($(cat /sys/class/thermal/thermal_zone0/temp) / 1000))"
    printf '    Memory       %s\n' "$(free -h | awk '/^Mem/ {print $3 " used of " $2}')"
    printf '    Pi storage   %s\n' "$(df -h / | awk 'NR==2 {print $4 " free of " $2}')"
    printf '    Apps drive   %s\n' "$(df -h . | awk 'NR==2 {print $4 " free of " $2}')"
    printf '    Network      %s\n' "$(hostname -I 2>/dev/null | grep . || echo 'not connected')"
    command -v Xorg >/dev/null && x=yes || x='no (windowed apps will not run)'
    printf '    Xorg         %s\n\n' "$x"
    printf '    Hold Select + Start to go back.\n'
    sleep 3
done
