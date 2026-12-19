P=$(pidof sp16-juce-app 2>/dev/null || ps | grep "[s]p16-ui" | head -1 | awk '{print $1}')
L=${L:-/run/sp16-app.log}
s() { for t in /proc/$P/task/*; do echo "$(cat $t/comm) $(awk '{print $14, $15}' $t/stat)"; done; }
x() { grep -c "audio: XRUN" $L; }
s > /tmp/ma; x1=$(x); w1=$(grep -c "track work" $L); sleep 20; s > /tmp/mb
awk 'NR==FNR{u[FNR]=$2; s[FNR]=$3; next} {du=$2-u[FNR]; ds=$3-s[FNR]; if (du+ds>0) printf "%5.1f %% (user %4.1f sys %4.1f) %s\n", (du+ds)/20, du/20, ds/20, $1}' /tmp/ma /tmp/mb | sort -rn | head -7
echo "xruns in 20 s: $(( $(x)-x1 ))"
grep -E "playing blocks|track work" $L | tail -2 | cut -c1-200
grep -E "touch strip|strip:" $L | tail -2 | cut -c1-150
echo "temp: $(cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null)"
