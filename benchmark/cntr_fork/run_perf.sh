#!/bin/bash

create_recycle_containers() {
	dummy_lowerdir=/root/dummy_rootfs
	test_case=$1
	IMAGE=docker.io/library/python3.6_$test_case:latest
	if [[ $test_case == go_* ]]; then
		IMAGE=docker.io/library/go-benchmark:latest
	fi

	for i in $(seq $2); do
		ctr run -d --cni $IMAGE fork$i /init
		sleep 0.5
		ctr c recycle fork$i $dummy_lowerdir
	done

	recycled_container=`ctr c ls | grep -v TASK | grep -v dummy_base | grep dummy | wc -l`
	echo "recycled containers ="$recycled_container
}

create_templ_container() {
	# use runc to avoid inherit containerd fifo
	mount | grep runc_store | awk '{print $3}' | xargs umount
	rm -rf /run/runc_store
	mkdir -p $LOWER_PATH
	mkdir -p $TEMPLATE_BUNDLE_PATH
	cp config.json $TEMPLATE_BUNDLE_PATH/config.json

	test_case=$1
	DOCKER_IMAGE=python3.6_$test_case

	if [[ $test_case == go_* ]]; then
		DOCKER_IMAGE=go-benchmark
		test_case=`echo "$test_case" | cut -d'_' -f 2`
		sed -i "s/RUNTIME=python/RUNTIME=golang/g" $TEMPLATE_BUNDLE_PATH/config.json
		sed -i "s/TEST_CASE=index/TEST_CASE=$test_case/g" $TEMPLATE_BUNDLE_PATH/config.json
	fi

	id=$(docker create $DOCKER_IMAGE)
	docker export $id  | tar -C $LOWER_PATH -xf -
	docker rm $id &> /dev/null

	cd $TEMPLATE_BUNDLE_PATH
	mkdir upper work rootfs
	mount -t overlay -o index=off,metacopy=off,lowerdir=$LOWER_PATH,upperdir=./upper,workdir=./work overlay ./rootfs

	# use runc 1.1.7 to avoid ghost fifo: /run/runc/tmpl_perf.cntr/agent.fifo
	$TEST_SRC/runc run -d template &> /dev/null
	cd - &> /dev/null
	sleep 3
	echo "build runc template container complete"
}

show_pstree() {
	echo -e "\n"
	if [ $tmpl_cpid -ne 0 ]; then
		pstree -p $tmpl_cpid
	fi

	for pid in $fork_cpid; do
		pstree -p $pid
	done
}

cntr_fork() {
	# sanity check
	echo -e "\n\n######## sanity check log ######## \n\n"
	$PSTREE_HOME/pstree-fork -t $tmpl_cpid -c
	if [ $? -ne 0 ]; then
		echo "TEST_UNSUPPORTED"
		exit 1
	fi

	echo -e "\n\n######## pstree-fork log ########\n\n"
	# kill all exist pstree-fork server
	killall -9 pstree-fork

	# server mode
	response=$TEST_SRC/response
	pid_file=$TEST_SRC/pid_file
	rm -rf $UDS_PATH $response $pid_file
	$PSTREE_HOME/pstree-fork -t $tmpl_cpid -s $UDS_PATH  -l $loglevel &

	sleep 0.5

	for i in `seq $1`; do
		pid=`ctr t ls | grep -w fork$i | awk '{print $2}'`
		rootfs=`mount | grep fork$i/rootfs | awk '{print $3}'`
		# copy template container's upper to target rootfs
		cp -r $TEMPLATE_BUNDLE_PATH/upper/* $rootfs
		echo "dst_ppid:${pid};fork$i;$rootfs;./update.json" >> $pid_file
	done

	$TEST_SRC/cntr_fork_client $UDS_PATH $pid_file > $response 2>&1
	cat $response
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
PSTREE_HOME=$TEST_SRC/pstree-fork/
CRIU_SRC=$PSTREE_HOME/criu/
LOWER_PATH=/run/runc_store/lowerdir
TEMPLATE_BUNDLE_PATH=/run/runc_store/template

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
loglevel=0
UDS_PATH="/var/run/pstree-fork.sock"


# pstree-fork is sensitive to max open files
ulimit -n 1024768

gcc -o cntr_fork_client cntr_fork_client.c -lpthread

echo -e "!!!PLEASE run clean-environment.sh FISRT!!!\n"

killall -9 dummy &> /dev/null
ps -ef | grep env/daemon-base-loop.py | awk '{print $2}' | xargs kill -9 &> /dev/null

# kill all runc container
for c in `runc list -q`; do
	runc delete -f $c &> /dev/null
done

# kill containerd container
for c in `ctr c ls -q`; do ctr t kill -s 9 -a $c &> /dev/null; done
sleep 1
for c in `ctr c ls -q`; do ctr c rm $c &> /dev/null; done

rm /var/lib/cni/networks/redisnet -rf

create_templ_container $TEST_CASE
create_recycle_containers $TEST_CASE $CONCURRENCY

tmpl_cpid=`runc list | grep template | awk '{print $2}'`
fork_cpid=`ctr t ls | grep fork | awk '{print $2}'`

cntr_fork $CONCURRENCY
show_pstree
