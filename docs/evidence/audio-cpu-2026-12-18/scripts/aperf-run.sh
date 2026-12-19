#!/bin/sh
# run on 6.12: $1 = arm name. Writes results to the eMMC data folder.
ARM=$1; D=/mnt/sp16/sp16boot/apps/k612test/aperf; O=/mnt/sp16/sp16boot/data/k612test/aperf-$ARM.txt
mkdir -p /dev/shm/aperf; cp $D/* /dev/shm/aperf/; chmod 755 /dev/shm/aperf/*; cd /dev/shm/aperf
mkdir -p /mnt/emmc; mountpoint -q /mnt/emmc || mount --bind /mnt/sp16 /mnt/emmc; P="/mnt/emmc/PIONEER DJ SAMPLER/Projects/Jammin With Jeff.prj"; echo "-- mcbench-hf full output once"; taskset 8 ./mcbench-hf bench "$P" 3000 2>&1 | head -20
{ echo "== $ARM $(uname -r) $(cat /proc/cmdline | grep -o 'nohz_full=[0-9]*')"; dmesg | grep -i "L2C" | head -3
  ./l2peek-hf 2>&1 | head -8
  for r in 1 2 3; do echo "-- mcbench-hf core3 run $r"; taskset 8 ./mcbench-hf bench "$P" 3000 2>&1 | tail -3; done
  for r in 1 2; do echo "-- mcbench-sf core3 run $r"; taskset 8 ./mcbench-sf bench "$P" 3000 2>&1 | tail -3; done
  echo "-- mcbench-hf core1"; taskset 2 ./mcbench-hf bench "$P" 3000 2>&1 | tail -3
  echo "-- sysbench core1"; ./sysbench-hf 1 2>&1 | tail -14
  echo "-- sysbench core3"; ./sysbench-hf 3 2>&1 | tail -14
  echo "temp $(cat /sys/class/thermal/thermal_zone0/temp)"; } > $O 2>&1
sync
