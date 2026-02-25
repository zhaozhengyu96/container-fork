#!/bin/bash

shellpid=`echo $$`
echo $shellpid >> /sys/fs/cgroup/memory/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/cpu/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/cpuset/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/pids/cgroup.procs
echo $$
cat /proc/self/cgroup
cat /proc/`echo $$`/cgroup

echo -e "!!!PLEASE run clean-environment.sh FISRT!!!\n"

if [ $# != 1 ]
then
	echo "no arguments"
	echo "usage: ./reuse-bench.sh #containernumber"
	exit 1
fi

container_num=$1
if [ $container_num -lt 1 ]
then
	echo "bad arguments"
	exit 1
fi



created_container=`ctr t ls | grep -v TASK | grep -v dummy_base | grep -v busybox | wc -l`
echo "created containers = "$created_container

#busybox_lowerdir=`mount | grep -w test1 | grep overlay | awk '{print $NF}' | cut -d ',' -f 3 | cut -d '=' -f 2`
busybox_lowerdir=`mount | grep -w test1 | grep overlay | awk '{print $3}'`
echo "busybox lowerdir = "$busybox_lowerdir

# prepare the recycled rootfs
cd ../
dummy_lowerdir=/root/dummy_rootfs
echo "dummy_base lowerdir = "$dummy_lowerdir
cd perf_test

# recycle them
echo -e "\n---begin recycle---\n"
for((i = 1; i <= $container_num ; i++));
do
	echo "recycling test"$i
	ctr c recycle test$i $dummy_lowerdir
done

recycled_container=`ctr c ls | grep -v TASK | grep -v dummy_base | grep dummy | wc -l`
echo "recycled containers ="$recycled_container


# prepare config-file for container reuse test
:>config.txt
for((i = 1; i <= $container_num ; i++));
do
	echo "test${i};$busybox_lowerdir;./update.json" >> config.txt
done


# build: running benchmark
echo -e "\n\n[RUNNING  BENCHMARK]\n\n"
gcc -o multi_ctr multi_ctr.c -lpthread
./multi_ctr $container_num config.txt

reused_container=`ctr c ls | grep -v TASK | grep $busybox_lowerdir | wc -l`
echo "reused containers ="$reused_container
