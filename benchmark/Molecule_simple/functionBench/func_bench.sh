#!/bin/bash

RUNC_ROOT=/run/containerd/runc/k8s.io/

create_templ_container() {
	IMAGE=docker.io/library/base-image:latest

	echo "RUNTIME=python" > env_file
	echo "TEST_CASE=index" >> env_file

	# privileged to setns & chroot for newly forked process
	# don't build pidns & netns （keep consistent with Molecule)
	ctr run -d --with-ns=pid:/proc/1/ns/pid --net-host --env-file ./env_file --privileged $IMAGE template /env/dumb-init -- python /env/daemon.py
	echo "build template container complete"
       	# wait for containers to complete startup
	sleep 1
}

create_recycle_containers() {
	test_case=$1
	IMAGE=docker.io/library/base-image:latest

	# NOTE: using trenv's runc!!!
	# don't build pidns & netns （keep consistent with Molecule)
        for i in $(seq $2); do
                ctr run -d --with-ns=pid:/proc/1/ns/pid --net-host $IMAGE target$i /init
        done
	sleep 1

        for i in $(seq $2); do
                ctr c recycle target$i xxx
	done
	sleep 1
        recycled_container=`ctr c ls | grep -v TASK | grep -v dummy_base | grep dummy | wc -l`
        echo "recycled containers ="$recycled_container
}


usage() {
	echo "Usage: $0 [test_case] [concurrency]";
	echo "	current supported test cases:"
	echo "		020.network-benchmark"
	echo "	      	110.dynamic-html"
	echo "	      	210.thumbnailer"
	echo "	      	411.image-recognition"
	echo "	      	501.graph-pagerank"
	
	exit 1
}

if [ $# -ne 2 ]; then
	usage
fi


shellpid=`echo $$`
echo $shellpid >> /sys/fs/cgroup/memory/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/cpu/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/cpuset/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/pids/cgroup.procs
cat /proc/self/cgroup


#test_case="411.image-recognition"
test_case=$1
concurrency=$2
test_dir=$PWD

# remove noexec to let runc happy
mount -o remount,exec /run

echo "Function-bench Tests: $test_case"

# kill containerd container
for c in `ctr c ls -q`; do ctr t kill -s 9 $c; done
sleep 1
for c in `ctr c ls -q`; do ctr t rm $c; ctr c rm $c; done

# prepare code volume on host
code_path=$PWD/codes/$test_case/code/
# copy code & criu image to tmpfs
rm -rf /run/Molecule/
mkdir -p /run/Molecule/code
cp $code_path/* /run/Molecule/code -r

create_templ_container
create_recycle_containers $test_case $concurrency

rm -rf /run/runc_log*
gcc -o multi_runc multi_runc.c -lpthread
./multi_runc $concurrency > result
test_start=`cat result | grep -e "test_start_time" | cut -d' ' -f2`
cat result
rm -rf result

# wait for invokeHandler()
sleep 5

for i in `seq $concurrency`; do
	rootfs=`mount | awk '{print $3}' | grep target$i -w`
	fork_start=`cat /run/runc_log$i | grep -e "start fork" | cut -d, -f3`
	fork_end=`cat /run/runc_log$i | grep -e "fork complete" | cut -d, -f3`
	load_code_start=`cat $rootfs/log.txt | grep startTime | cut -d' ' -f2`
	load_code_end=`cat $rootfs/log.txt | grep retTime | cut -d' ' -f 2`
	echo $((fork_start - test_start)) $((fork_end - fork_start)) $((load_code_end - load_code_start)) $((load_code_end - test_start)) >> result
done

echo "reuse_time fork_time code_load_time total_time(ms)"
cat result  | awk '{print $4}' | sort -n
