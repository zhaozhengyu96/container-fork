#!/bin/bash

create_recycle_containers() {
	rm -rf ./config.txt
	IMAGE=docker.io/library/base-image:latest

	for i in $(seq $2); do
		ctr run -d --privileged --net-host $IMAGE trenv$i /init-trenv
		sleep 0.2
		ctr c recycle trenv$i xxx
		echo "trenv$i;xxx;/run/trenv/image/trenv$i/update.json" >> ./config.txt
	done

	recycled_container=`ctr c ls | grep -v TASK | grep -v dummy_base | grep dummy | wc -l`
	echo "recycled containers ="$recycled_container
	sleep 1
}

prepare_lazy_page_deamon() {
	curr=$PWD
	LOWER=/run/trenv/image/lower/
	IMGAE=/run/trenv/image/
	cd $IMGAE
	for i in $(seq $1); do
		mkdir trenv$i
		cd trenv$i
		cp $LOWER/update.json ./
		sed -i "s/FIXME/trenv$i/g" ./update.json
		mkdir upper work image
		mount -t overlay -o index=off,metacopy=off,lowerdir=$LOWER,upperdir=./upper,workdir=./work overlay ./image
		criu lazy-pages -D ./image > /dev/null &
		cd ..
	done
	cd $curr
}

show_pstree() {
	echo -e "\n"
	cpids=`ctr t ls | grep trenv | awk '{print $2}'`
	for pid in $cpids; do
		pstree -p $pid
	done
}

usage() {
        echo "Usage: $0 [test_case] [concurrency]";
        echo "  current supported test cases:"
        echo "          020.network-benchmark"
        echo "          110.dynamic-html"
        echo "          210.thumbnailer"
        echo "          411.image-recognition"
        echo "          501.graph-pagerank"
        echo "          go_hello-world"
        echo "          go_json"
        echo "          go_markdown"
        echo "          go_goml"
        echo "          go_tensorflow"

        exit 1
}

# this may be changed by xfs mode, so put it here.
TEST_SRC=`pwd`

if [ $# -ne 2 ]; then
	usage
fi

shellpid=`echo $$`
echo $shellpid >> /sys/fs/cgroup/memory/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/cpu/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/cpuset/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/pids/cgroup.procs
echo $$
cat /proc/self/cgroup

TEST_CASE=$1
CONCURRENCY=$2
LOWER=/run/trenv/image/lower/

# pstree-fork is sensitive to max open files
ulimit -n 1024768

gcc -o multi_ctr multi_ctr.c -lpthread

# kill containerd container
for c in `ctr c ls -q`; do ctr t kill -s 9 -a $c &> /dev/null; done
sleep 1
for c in `ctr c ls -q`; do ctr c rm $c &> /dev/null; done
sleep 1

# kill criu lazy-pages deamon
killall -9 criu 2> /dev/null
sleep 2
mount | awk '{print $3}' | grep "trenv/image" | xargs umount 2> /dev/null

rm /var/lib/cni/networks/redisnet -rf

# prepare env file for ctr run --env-file
if [[ $TEST_CASE == go_* ]]; then
        case=`echo "$TEST_CASE" | cut -d'_' -f 2`
        echo "RUNTIME=golang" > env_file
        echo "TEST_CASE=$case" >> env_file
else
        echo "RUNTIME=python" > env_file
        echo "TEST_CASE=index" >> env_file
fi

# prepare code volume on host
if [[ $TEST_CASE == go_* ]]; then
	code_path=$PWD/codes/go-benchmark/code/
else
	code_path=$PWD/codes/$TEST_CASE/code/
fi

image_path=$PWD/checkpoint/$TEST_CASE/

# copy code & criu image to tmpfs
rm -rf /run/trenv/
mkdir -p /run/trenv/code
mkdir -p $LOWER
cp $code_path/* /run/trenv/code -r
cp $image_path/* $LOWER -r
cp ./update.json $LOWER

prepare_lazy_page_deamon $CONCURRENCY
create_recycle_containers $TEST_CASE $CONCURRENCY
$TEST_SRC/multi_ctr ./config.txt > result

test_start=`cat result | grep -e "test_start_time" | cut -d' ' -f2`
rm -rf result
sleep 5

for i in `seq $CONCURRENCY`; do
	rootfs=`mount | awk '{print $3}' | grep trenv$i/rootfs -w`
	criu_log=$rootfs/criu.log
	tmp=`cat $criu_log | tail -1 | sed "s/[()]//g" | cut -d' ' -f1 | bc`
	criu_time=`echo "scale=0; ($tmp * 1000)/1" | bc`
	criu_end=`cat $criu_log | grep -e "criu_end_time" | cut -d' ' -f3`
	echo $((criu_end - test_start)) >> result
done

#show_pstree
cat result | sort -n
