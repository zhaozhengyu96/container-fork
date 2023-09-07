#!/bin/bash

# fault injection test

build() {
	make -j `nproc` -C $PSTREE_HOME clean
	make -j `nproc` -C $PSTREE_HOME
}

clean() {
	rm -rf $OUTPATH
	mkdir -p $OUTPATH

	# delete all running containers
	runnings=`runc list | grep -v BUNDLE | awk '{print $1}'`
	for running in $runnings; do
		echo "deleting container $running ..."
		runc delete -f $running > /dev/null 2>&1 &
	done
	wait

	# umount all container's rootfs
	for m in `mount | grep pstree-fork | awk '{print $3}'`; do
		umount $m
	done

	# kill all pstree-fork server
	killall -9 pstree-fork
}

process_status() {
	echo `pgrep pstree-fork | wc -l`
}

container_status() {
	type=$1
	status=`runc list | grep ${type}_${TEST_CASE} | awk '{print $3}'`
	if [ $status == "stopped" ]; then
		echo "0"
	else
		echo "1"
	fi
}

check_result() {
	target_str=$1
	proc_status=$(process_status)
	tmpl_cntr=$(container_status "tmpl")
	fork_cntr=$(container_status "fork")
	curr_str="$proc_status $tmpl_cntr $fork_cntr"

	if [ "$curr_str" == "$target_str" ]; then
		echo "PASS"
	else
		echo "FAIL"
	fi
}

fit_test() {
	local result=$OUTPATH/fit.result

	for fault in `seq 1 $NR_FAULT`; do
		# inject pstree fault
		export PSTREE_FAULT=$fault
		log=$OUTPATH/${TEST_CASE}_$fault.log

		./run.sh -s -b 1 $TEST_CASE > $log 2>&1
		sleep 1;
		expect=EXPECT_$fault
		state=$(check_result "${!expect}")
		printf "%-40s %s\n" FIT_$fault  $state | tee -a $result
	done
}


# should run test as root
if [ `whoami` = "root" ];then
	echo "root verified"
else
	sudo bash -c "$0 $*"
	exit
fi

TEST_SRC=`pwd`
PSTREE_HOME=$TEST_SRC/../
OUTPATH="output"
TEST_CASE=fpu00
NR_FAULT=4

# expected result for FI_XXX:
# nr of pstree-fork process, tmpl container status, target container status
EXPECT_1="0 0 1"
EXPECT_2="0 0 0"
EXPECT_3="1 1 0"
EXPECT_4="1 1 0"

clean
build
fit_test
