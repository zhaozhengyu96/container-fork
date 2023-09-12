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

create_target_containers() {
	lowdir=$LOWDIR
	testdir=$TEST_DIR
	nr=$batch

	if [ -z $batch ]; then
		nr=1
	fi

	for i in $(seq $nr); do
		oldpath=`pwd`
		cpath=$FORK_CPATH"."$i
		cname=$FORK$i
		umount $testdir/$cpath/rootfs

		# prepare rootfs for forked-container
		cd $testdir
		rm $cpath -rf
		mkdir $cpath
		cd $cpath
		mkdir work rootfs
		cp -r -p $testdir/$TMPL_CPATH/upper $testdir/$cpath/
		mount -t overlay overlay -o lowerdir=$lowdir,upperdir=./upper,workdir=./work ./rootfs
		cp $TEST_SRC/configs/forked_config.json config.json
		sed -i -e "s/forked/${cname}/g" config.json
		sed -i -e "s@debuglog@${DEBUG_LOG}@g" config.json
		runc run -d $cname
		cd $oldpath
	done
}

create_container() {
	lowdir=$LOWDIR
	testdir=$TEST_DIR
	oldpath=`pwd`

	umount $testdir/$TMPL_CPATH/rootfs
	mkdir -p $testdir
	cd $testdir
	rm $TMPL_CPATH -rf

	if [ ! -f $DEBUG_LOG ]; then
		mkdir -p $TEST_SRC/output
		touch $DEBUG_LOG
	fi

	# prepare rootfs for template-container
	mkdir $TMPL_CPATH
	cd $TMPL_CPATH
	mkdir upper work rootfs
	mount -t overlay overlay -o lowerdir=$lowdir,upperdir=./upper,workdir=./work ./rootfs
	cp $TEST_SRC/configs/template_config.json config.json
	sed -i -e "s/template/${TMPL}/g" config.json
	sed -i -e "s@debuglog@${DEBUG_LOG}@g" config.json
	cp $TEST_BIN rootfs/usr/bin/victim
	runc run -d $TMPL
	cd $oldpath

	# wait for template containers complete creating files in upper
	sleep 1

	# wait util container are fully started
	create_target_containers
	sleep 0.5

	# show containers
	runc list | grep -e $TMPL -e $FORK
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

pstree_fork() {
	# sanity check
	echo -e "\n\n######## sanity check log ######## \n\n"
	$PSTREE_HOME/pstree-fork -t $tmpl_cpid -c
	if [ $? -ne 0 ]; then
		echo "TEST_UNSUPPORTED"
		exit 1
	fi

	echo -e "\n\n######## pstree-fork log ########\n\n"
	if [ -z $batch ]; then
		$PSTREE_HOME/pstree-fork -t $tmpl_cpid -d $fork_cpid -l $loglevel
		return
	fi

	# kill all exist pstree-fork server
	killall -9 pstree-fork

	# server mode
	response=$TEST_SRC/response
	pid_file=$TEST_SRC/pid_file
	rm -rf $UDS_PATH $response $pid_file
	$PSTREE_HOME/pstree-fork -t $tmpl_cpid -s $UDS_PATH  -l $loglevel &

	sleep 0.5

	for pid in $fork_cpid; do
		echo "dst_ppid:${pid}" >> $pid_file
	done

	$TEST_SRC/tools/pstree_fork_client $UDS_PATH $pid_file > $response 2>&1
}

send_sigusr1() {
	for pid in $fork_cpid; do
		forked_victim=`ps -ef | grep -w $pid | grep victim | awk '{print $2}'`
		echo -e "\nSending SIGUSR1 to newly forked process $forked_victim"
		kill -SIGUSR1 $forked_victim
	done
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

while getopts "spb:" o; do
	case "${o}" in
	s)
		skip=true
		;;
	p)
		perf=true
		;;
	b)
		batch=$OPTARG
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
CRIU_SRC=$PSTREE_HOME/criu/
LOWDIR="/tmp/debian-rootfs"
TEST_DIR="/tmp/pstree-fork-test"
TEST_CASE=$1
TEST_BIN=$TEST_SRC/static/$TEST_CASE
PERF_FLAG="PERF="
loglevel=4

if [ -z $TEST_CASE ]; then
	TEST_CASE=victim
	TEST_BIN=$TEST_SRC/tools/victim
fi

if [ ! -z $perf ]; then
	TEST_CASE=perf
	TEST_BIN=$TEST_SRC/tools/perf
	PERF_FLAG="PERF=-DPERF_TEST"
	loglevel=0
fi

TMPL=tmpl_${TEST_CASE}.cntr
FORK=fork_${TEST_CASE}.cntr
TMPL_CPATH=tmpl_cntr_${TEST_CASE}
FORK_CPATH=fork_cntr_${TEST_CASE}
UDS_PATH="/var/run/pstree-fork.sock"
DEBUG_LOG=${TEST_SRC}/output/${TEST_CASE}.log

if [ -z $skip ]; then
	build
	prepare_lowdir $LOWDIR
fi

if [ ! -f $TEST_BIN ]; then
	echo -e "\nTest case $TEST_BIN doesn't exist!\n"
	exit
fi

kill_container
create_container

tmpl_cpid=`sudo runc list | grep $TMPL | awk '{print $2}'`
fork_cpid=`sudo runc list | grep $FORK | awk '{print $2}'`

pstree_fork
show_pstree
# kick victim to let test go
send_sigusr1
