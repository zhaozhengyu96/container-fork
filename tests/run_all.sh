#!/bin/bash

build() {
	# make libcompel
	make -j `nproc` -C $CRIU_SRC

	# clean firstly to avoid using obsolete files (w/o update libcompel)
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

test_one() {
	local case=$1
	local job=$2

	local log=$OUTPATH/$case.log
	local result=$OUTPATH/test$job.result
	local retry=100
	local state=INVALID
	local i

	./run.sh -s $case > $log 2>&1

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
	echo "Usage: $0 [-j nr_jobs]";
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

while getopts "j:" o; do
	case "${o}" in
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

TEST_SRC=`pwd`
PSTREE_HOME=$TEST_SRC/../
CRIU_SRC=$PSTREE_HOME/criu
TEST_CASES=`cd $TEST_SRC/static/; ls *.c | sed 's/\.c//g'; cd $TEST_SRC`
OUTPATH="output"

clean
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
