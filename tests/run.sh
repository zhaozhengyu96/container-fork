#!/bin/bash

build() {
	# make libcompel
	make -j `nproc` -C $CRIU_SRC

	# clean firstly to avoid using obsolete files (w/o update libcompel)
	make -j `nproc` -C $PSTREE_HOME clean
	make -j `nproc` -C $PSTREE_HOME "$PERF_FLAG"
}

kill_container() {
	# kill running container
	runnings=`runc list | grep -e $TMPL -e $FORK | awk '{print $1}'`
	for running in $runnings; do
		echo "deleteing container $running ..."
		runc delete -f $running > /dev/null 2>&1
	done
}

prepare_lowdir() {
	lowdir=$1
	rm $lowdir -rf
	mkdir -p $lowdir

	debian_id=$(docker ps -a | grep debian | head -1 | awk '{print $1}')
	if [ -z $debian_id ]; then
		docker build -t debian-cntr ./configs
		debian_id=$(docker create debian-cntr)
	fi

	docker export $debian_id | tar -C $lowdir -xvf - >/dev/null 2>&1
}

create_container() {
	lowdir=$1
	testdir=$2
	oldpath=`pwd`

	umount $testdir/$TMPL_CPATH/rootfs
	umount $testdir/$FORK_CPATH/rootfs
	mkdir -p $testdir
	cd $testdir
	rm $TMPL_CPATH $FORK_CPATH -rf

	# prepare rootfs for template-container
	mkdir $TMPL_CPATH
	cd $TMPL_CPATH
	mkdir upper work rootfs
	mount -t overlay overlay -o lowerdir=$lowdir,upperdir=./upper,workdir=./work ./rootfs
	cp $TEST_SRC/configs/template_config.json config.json
	sed -i -e "s/template/${TMPL}/g" config.json
	cp $TEST_BIN rootfs/usr/bin/victim
	runc run -d $TMPL

	# wait for template containers complete creating files in upper
	sleep 1

	# prepare rootfs for forked-container
	cd $testdir
	mkdir $FORK_CPATH
	cd $FORK_CPATH
	mkdir work rootfs
	cp -r -p $testdir/$TMPL_CPATH/upper $testdir/$FORK_CPATH/
	mount -t overlay overlay -o lowerdir=$lowdir,upperdir=./upper,workdir=./work ./rootfs
	cp $TEST_SRC/configs/forked_config.json config.json
	sed -i -e "s/forked/${FORK}/g" config.json
	runc run -d $FORK

	# wait util container are fully started
	sleep 0.5

	# show containers
	runc list | grep -e $TMPL -e $FORK
	cd $oldpath
}

show_pstree() {
	echo -e "\n"
	if [ $tmpl_cpid -ne 0 ]; then
		pstree -p $tmpl_cpid
	fi

	if [ $fork_cpid -ne 0 ]; then
		pstree -p $fork_cpid
	fi
}

usage() {
	echo "Usage: $0 [-s] [-p] [test_case]";
	echo "       -s: skip build and prepare stage"
	echo "       -p: run performance test"
	exit 1;
}


# should run test as root
if [ `whoami` = "root" ];then
	echo "root verified"
else
	sudo bash -c "$0 $*"
	exit
fi

while getopts "sp" o; do
	case "${o}" in
	s)
		skip=true
		;;
	p)
		perf=true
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
CRIU_SRC=$PSTREE_HOME/../../../
LOWDIR="/tmp/debian-rootfs"
TEST_DIR="/tmp/pstree-fork-test"
TEST_CASE=$1
TEST_BIN=$TEST_SRC/static/$TEST_CASE
PERF_FLAG="PERF="

if [ -z $TEST_CASE ]; then
	TEST_CASE=victim
	TEST_BIN=$TEST_SRC/tools/victim
fi

if [ ! -z $perf ]; then
	TEST_CASE=perf
	TEST_BIN=$TEST_SRC/tools/perf
	PERF_FLAG="PERF=-DPERF_TEST"
fi

TMPL=tmpl_${TEST_CASE}.cntr
FORK=fork_${TEST_CASE}.cntr
TMPL_CPATH=tmpl_cntr_${TEST_CASE}
FORK_CPATH=fork_cntr_${TEST_CASE}


if [ -z $skip ]; then
	build
	prepare_lowdir $LOWDIR
fi

if [ ! -f $TEST_BIN ]; then
	echo -e "\nTest case $TEST_BIN doesn't exist!\n"
	exit
fi

kill_container
create_container $LOWDIR $TEST_DIR

tmpl_cpid=`sudo runc list | grep $TMPL | awk '{print $2}'`
fork_cpid=`sudo runc list | grep $FORK | awk '{print $2}'`

$PSTREE_HOME/pstree-fork -t $tmpl_cpid -d $fork_cpid
show_pstree

# kick victim to let test go
forked_victim=`ps -ef | grep -w $fork_cpid | grep victim | awk '{print $2}'`
echo -e "\nSending SIGUSR1 to newly forked process $forked_victim"
kill -SIGUSR1 $forked_victim
