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
	echo "usage: ./vanilla-bench.sh #containernumber"
	exit 1
fi

container_num=$1
if [ $container_num -lt 1 ]
then
	echo "bad arguments"
	exit 1
fi


# build: running benchmark
echo -e "\n\n[RUNNING  BENCHMARK] do not worry, even creating 500 containers only takes one minute\n\n"
gcc -o multi_create multi_create.c -lpthread
./multi_create $container_num
