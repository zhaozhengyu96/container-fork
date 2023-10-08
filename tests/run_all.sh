#!/bin/bash

build() {
	# make libcompel
	make -j `nproc` -C $CRIU_SRC

	# clean firstly to avoid using obsolete files (w/o update libcompel)
	make -j `nproc` -C $PSTREE_HOME clean
	make -j `nproc` -C $PSTREE_HOME
	# this is required to make debian-rootfs(./run.sh -s skip this)
	if [ ! -z $use_xfs ]; then
		./run.sh -x >/dev/null 2>&1
	fi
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

setup_xfs_device() {
	# XFS_DEVICE_RELATED
	# the file to be losetup as LOOP_DEVICE
	local XFS_IMG_FILE="/tmp/xfs-loop.img"
	local LOOP_DEVICE="/dev/loop100"
	# the mountpoint of xfs filesystem
	local XFS_DISK="/tmp/xfs_disk"
	local XFS_TEST_SRC=$XFS_DISK/$RELATIVE_TEST_PATH
	local XFS_PSTREE_FORK_SRC=$XFS_TEST_SRC/../

	umount $XFS_DISK
	losetup -d $LOOP_DEVICE
	rm $XFS_DISK $XFS_IMG_FILE -rf

	# mkfs xfs and mount
	mkdir -p $XFS_DISK
	dd if=/dev/zero of=$XFS_IMG_FILE bs=1G count=1
	mkfs.xfs  -m reflink=1 $XFS_IMG_FILE
	losetup $LOOP_DEVICE $XFS_IMG_FILE
	mount -t xfs $LOOP_DEVICE $XFS_DISK

	# copy source code of pstree-fork to xfs_disk
	mkdir -p $XFS_PSTREE_FORK_SRC
	cp -r $PSTREE_HOME $XFS_PSTREE_FORK_SRC

	TEST_SRC=$XFS_TEST_SRC
	PSTREE_HOME=$XFS_PSTREE_FORK_SRC
	OUTPATH=$TEST_SRC/"output"
	mkdir -p $OUTPATH
	cd $XFS_TEST_SRC
}

test_one() {
	local case=$1
	local job=$2

	local log=$OUTPATH/$case.log
	local result=$OUTPATH/test$job.result
	local retry=100
	local state=INVALID
	local i

	if [ ! -z $use_xfs ]; then
		./run.sh -x -s $case > $log 2>&1
	else
		./run.sh -s $case > $log 2>&1
	fi

	for i in `seq $retry`; do
		sleep 0.1;

		grep TEST_UNSUPPORTED $log > /dev/null 2>&1
		if [ $? -eq 0 ]; then
			state=UNSUPPORTED
			break;
		fi

		grep -e TEST_FAIL -e TEST_ERROR $log > /dev/null 2>&1
		if [ $? -eq 0 ]; then
			state=FAIL
			break;
		fi

		grep TEST_PASS $log > /dev/null 2>&1
		if [ $? -eq 0 ]; then
			state=PASS
			break
		fi
	done

	printf "%-40s %s\n" $case $state | tee -a $result
}

run_one_job() {
	local job_id=$1

	local size=`echo $TEST_CASES | wc -w`
	local group=`echo "($size + $jobs - 1) / $jobs" | bc`
	local start=`echo "$group * ($job_id - 1) + 1" | bc`
	local end=`echo "$group * $job_id" | bc`
	local cases=`echo $TEST_CASES | cut -d ' ' -f$start-$end`
	local c

	echo "$job_id : size=$size, start=$start, end=$end, $cases"
	for c in $cases; do
		test_one $c $job_id
	done
}

usage() {
	echo "Usage: $0 [-x] [-j nr_jobs]";
	echo "       -x: run test in xfs filesystem"
	echo "       -j nr_jobs: run test in multiple process mode"
	exit 1;
}

# should run test as root
if [ `whoami` = "root" ];then
	echo "root verified"
else
	sudo bash -c "$0 $*"
	exit
fi

# this may be changed by xfs mode, so put it here.
TEST_SRC=`pwd`
RELATIVE_TEST_PATH=$(basename "$(dirname "$TEST_SRC")")/$(basename "$TEST_SRC")
PSTREE_HOME=$TEST_SRC/../
CRIU_SRC=$PSTREE_HOME/criu
TEST_CASES=`cd $TEST_SRC/static/; ls *.c | sed 's/\.c//g'; cd $TEST_SRC`
OUTPATH="output"
ORIG_TEST_SRC=$TEST_SRC

# first kill all containers and umount their rootfs
clean

while getopts "xj:" o; do
	case "${o}" in
	x)
		setup_xfs_device
		use_xfs=true
		;;
	j)
		jobs=$OPTARG
		;;
	*)
		usage
		exit
		;;
	esac
done
shift $((OPTIND-1))

build

if [ -z $jobs ]; then
	jobs=1
fi

# run all test cases
for j in `seq $jobs`; do
	run_one_job $j &
done

wait
sort -k1 $OUTPATH/test*.result > result
rm -rf $OUTPATH/test*.result

if [ ! -z $use_xfs ]; then
	# move log from xfs_disk pstree-fork test dir to current dir
	cp result $ORIG_TEST_SRC
	cp -r $OUTPATH $ORIG_TEST_SRC
fi
