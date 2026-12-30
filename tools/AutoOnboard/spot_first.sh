#!/bin/bash
# First thing a rented analysis server runs (cloud-init user data, as root, before anything is installed or copied): its own stops.
# Nearest existing: server_agent.py idle (installed later by machine_setup.sh; counts an open ssh session and any kit process as busy,
# so a hung job keeps it on, and it has no end time). This one needs nothing but the image, and its end time always wins.
# Every minute phangrade-stop.timer runs phangrade-stop:
#   end time   the epoch second in /etc/phangrade-stop (kept on the disk, so a reboot changes nothing) has come: off, whatever is running
#   idle       under half a core and under 100 KB/s of network for IDLE minutes: off. While results have changed since the last copy home
#              (~/dp/.work/pulled-at, written by spot_sync.py) it waits HOLD minutes instead
# "off" ends the server for good: it is launched with InstanceInitiatedShutdownBehavior=terminate and its disk goes with it.
# A second stop that does not depend on the timer is set at each start: a scheduled shutdown 6 minutes after the end time (Ubuntu refuses
# logins for the 5 minutes before one, and the last copy home comes in just before the end).
set -u
END=@END@; IDLE=@IDLE@; HOLD=@HOLD@
printf '%s\n' "$END" > /etc/phangrade-stop; printf '%s %s\n' "$IDLE" "$HOLD" > /etc/phangrade-idle; chmod 644 /etc/phangrade-stop /etc/phangrade-idle
cat > /usr/local/sbin/phangrade-stop <<'STOP'
#!/bin/bash
S=/var/lib/phangrade-stop; mkdir -p $S; now=$(date +%s)
off() { echo "$(date -Is) off: $1" >> $S/log; [ -e $S/whatif ] && exit 0; sync; shutdown -h now || systemctl poweroff -ff || echo o > /proc/sysrq-trigger; exit 0; }
end=$(cat /etc/phangrade-stop 2>/dev/null); case "$end" in ''|*[!0-9]*) off "no readable end time";; esac
[ "$now" -ge "$end" ] && off "end time"
read -r idle hold < /etc/phangrade-idle
cpu=$(awk '/^cpu /{printf "%.0f", $2+$3+$4+$7+$8+$9}' /proc/stat); hz=$(getconf CLK_TCK)
net=$(awk 'NR>2{sub(/:/," "); if ($1!="lo") s+=$2+$10} END{printf "%.0f", s}' /proc/net/dev)
read -r t0 c0 n0 b0 < $S/last 2>/dev/null || { t0=$now; c0=$cpu; n0=$net; b0=$now; }
dt=$((now - t0)); [ "$dt" -lt 1 ] && dt=1
if [ $(( (cpu - c0) * 10 / hz / dt )) -ge 5 ] || [ $(( (net - n0) / dt )) -ge 100000 ] || [ "$c0" -gt "$cpu" ]; then b0=$now; fi
echo "$now $cpu $net $b0" > $S/last
quiet=$(( (now - b0) / 60 )); [ "$quiet" -lt "$idle" ] && exit 0
home=$(ls -d /home/*/dp 2>/dev/null | head -1)
if [ -n "$home" ] && [ "$quiet" -lt "$hold" ]; then
    mark="$home/.work/pulled-at"; [ -e "$mark" ] || mark=/etc/phangrade-stop
    [ -n "$(find "$home"/games/*/decomp*/state "$home"/games/*/decomp*/harness -newer "$mark" -type f -print -quit 2>/dev/null)" ] && exit 0
fi
off "idle for $quiet minutes"
STOP
printf '#!/bin/bash\nm=$(( ($(cat /etc/phangrade-stop) - $(date +%%s)) / 60 + 6 ))\nshutdown -h +$(( m > 1 ? m : 1 ))\n' > /usr/local/sbin/phangrade-end
chmod 755 /usr/local/sbin/phangrade-stop /usr/local/sbin/phangrade-end
printf '[Unit]\nDescription=Phangrade analysis: end time and idle stop\n\n[Service]\nType=oneshot\nExecStart=/usr/local/sbin/phangrade-stop\nTimeoutStartSec=50\n' > /etc/systemd/system/phangrade-stop.service
printf '[Unit]\nDescription=Phangrade analysis: every minute\n\n[Timer]\nOnBootSec=60\nOnUnitActiveSec=60\nAccuracySec=5\n\n[Install]\nWantedBy=timers.target\n' > /etc/systemd/system/phangrade-stop.timer
printf '[Unit]\nDescription=Phangrade analysis: second stop at the end time\n\n[Service]\nType=oneshot\nRemainAfterExit=yes\nExecStart=/usr/local/sbin/phangrade-end\n\n[Install]\nWantedBy=multi-user.target\n' > /etc/systemd/system/phangrade-end.service
systemctl daemon-reload
systemctl enable --now phangrade-stop.timer phangrade-end.service || shutdown -h now "the stops could not be installed"
U=$(id -nu 1000); install -d -m 700 -o "$U" -g "$U" "/home/$U/.ssh"
printf '%s\n' '@SSHKEY@' >> "/home/$U/.ssh/authorized_keys"; chown "$U:$U" "/home/$U/.ssh/authorized_keys"; chmod 600 "/home/$U/.ssh/authorized_keys"
touch /var/lib/phangrade-stop/ready 2>/dev/null || { mkdir -p /var/lib/phangrade-stop && touch /var/lib/phangrade-stop/ready; }
