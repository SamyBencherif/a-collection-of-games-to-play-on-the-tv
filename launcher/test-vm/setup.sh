# Runs inside the virtual machine before it starts up: makes a blank, Pi-like system in memory
# and installs the launcher from the virtual USB drive with the real installer.
exec 2>&1
mkdir -p /media; for i in $(seq 50); do [ -b /dev/sda ] && break; sleep .2; done
for d in /etc/systemd/system /etc/X11 /home /root /etc/sudoers.d /var /opt /media; do mount -t tmpfs tmp $d; done
mkdir -p /var/{log,lib,cache,tmp,spool} /home/orangepi; chown 1000:1000 /home/orangepi; ln -s /run /var/run
printf 'root:x:0:0::/root:/bin/bash\norangepi:x:1000:1000::/home/orangepi:/bin/bash\n' > /tmp/pw; grep -vE '^root:|:1000:1000:' /etc/passwd >> /tmp/pw; rm -f /etc/passwd; cat /tmp/pw > /etc/passwd
sed 's/samyb//; s/,$//' /etc/group > /tmp/g; echo 'orangepi:x:1000:' >> /tmp/g; rm -f /etc/group; cat /tmp/g > /etc/group
rm -f /etc/shadow /etc/fstab /etc/sudoers /etc/machine-id /etc/gshadow /etc/crypttab; printf 'root::19000::::::\norangepi:!:19000::::::\n' > /etc/shadow; chmod 600 /etc/shadow
: > /etc/fstab; printf 'root ALL=(ALL) ALL\n@includedir /etc/sudoers.d\n' > /etc/sudoers; chmod 440 /etc/sudoers; echo 00112233445566778899aabbccddeeff > /etc/machine-id
ln -s /usr/lib/systemd/system/graphical.target /etc/systemd/system/default.target
mkdir -p /usr/lib/aarch64-linux-gnu; : > /usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1
mkdir /mnt/usb /mnt/card; mount -t exfat -o umask=022 /dev/sda /mnt/usb && cp -r /mnt/share/drive/* /mnt/usb/
mount --bind / /mnt/card; for d in etc/systemd/system etc/X11 home opt media etc/sudoers.d; do mount --bind /$d /mnt/card/$d; done
bash /mnt/usb/launcher/install.sh --root /mnt/card; echo "INSTALL EXIT $?"; umount /mnt/usb; umount -R /mnt/card
