#!/bin/sh
L=${L:-/mnt/emmc/sp16boot/sp16app-data/sp16app.log}
w() { k=$(grep -ac "aprof PLAYING" $L); until [ $(grep -ac "aprof PLAYING" $L) -ge $((k + $1)) ]; do sleep 2; done; }
until tail -n 400 $L | grep -aq "aprof: PLAY$"; do sleep 2; done; w 2
echo "== $(uname -r)"
grep -a "multicore\|audioCores\|audio cores" $L | tail -1 | cut -c1-160
cat /proc/stat > /tmp/s0; sleep 20; cat /proc/stat > /tmp/s1
echo "== per CPU over 20 s (busy % = user+nice+sys+irq+softirq)"
awk 'NR==FNR{if($1~/^cpu/)for(i=2;i<=8;i++)a[$1,i]=$i;next} $1~/^cpu/{t=0;b=0;for(i=2;i<=8;i++){d=$i-a[$1,i];t+=d; if(i!=5&&i!=6)b+=d}; printf "%s busy %5.1f%% (user %4.1f sys %4.1f irq+soft %4.1f)\n",$1,t?100*b/t:0,t?100*($2-a[$1,2])/t:0,t?100*($4-a[$1,4])/t:0,t?100*($7-a[$1,7]+$8-a[$1,8])/t:0}' /tmp/s0 /tmp/s1
grep -a "aprof PLAYING" $L | tail -1 | sed "s/.*cpu us per block: //; s/| syscalls.*//" | sed "s/.*| total/total/"
grep -a "audio: period 64 x 2, playing blocks [1-9]" $L | tail -1 | sed "s/.*playing blocks/playing blocks/" | cut -c1-330
echo "temp $(cat /sys/class/thermal/thermal_zone0/temp)"
