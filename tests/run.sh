#!/bin/bash

build() {
	# make libcompel
	make -j `nproc` -C $CRIU_SRC

	# clean firstly to avoid using obsolete files (w/o update libcompel)
	make -j `nproc` -C $PSTREE_HOME clean
	make -j `nproc` -C $PSTREE_HOME
}

kill_container() {
	# kill running container
	runnings=`runc list | grep -v BUNDLE | awk '{print $1}'`
	echo "$runnings"
	for running in $runnings; do
		runc delete -f $running
	done
}

prepare_lowdir() {
	lowdir=$1
	rm $lowdir -rf
	mkdir -p $lowdir

	busybox_id=$(docker ps -a | grep busybox | head -1 | awk '{print $1}')
	if [ -z $busybox_id ]; then
		busybox_id = $(docker create busybox)
	fi

	docker export $busybox_id | tar -C $lowdir -xvf - >/dev/null 2>&1
}

create_container() {
	lowdir=$1
	testdir=$2
	oldpath=`pwd`

	umount $testdir/template_container/rootfs
	umount $testdir/forked_container/rootfs
	rm $testdir -rf
	mkdir -p $testdir
	cd $testdir

	# install dumb-init
	download=`which dumb-init`
	if [ -z $download ]; then
		apt install dumb-init -y
	fi

	# prepare rootfs for template-container
	mkdir template_container
	cd template_container
	mkdir upper work rootfs
	mount -t overlay overlay -o lowerdir=$lowdir,upperdir=./upper,workdir=./work ./rootfs
	cp $TEST_SRC/configs/template_config.json config.json
	cp $TEST_SRC/static/$TEST_CASE rootfs/usr/bin/victim
	cp /usr/bin/dumb-init rootfs/usr/bin/
	runc run -d template

	# wait for template containers complete creating files in upper
	sleep 1

	# prepare rootfs for forked-container
	cd $testdir
	mkdir forked_container
	cd forked_container
	mkdir work rootfs
	cp -r $testdir/template_container/upper $testdir/forked_container/
	mount -t overlay overlay -o lowerdir=$lowdir,upperdir=./upper,workdir=./work ./rootfs
	cp $TEST_SRC/configs/forked_config.json config.json
	runc run -d forked

	# wait util container are fully started
	sleep 0.5

	# show containers
	runc list
	cd $oldpath
}

show_pstree() {
	echo -e "\n"
	if [ $template_cpid -ne 0 ]; then
		pstree -p $template_cpid
	fi

	if [ $forked_cpid -ne 0 ]; then
		pstree -p $forked_cpid
	fi
}

usage() {
	echo "Usage: $0 [-s] [test_case]";
	echo "       -s: skip build and prepare stage"
	exit 1;
}


# should run test as root
if [ `whoami` = "root" ];then
	echo "root verified"
else
	sudo bash -c "$0 $*"
	exit
fi

while getopts ":s" o; do
    case "${o}" in
        s)
            skip=true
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

LOWDIR="/tmp/busybox-rootfs"
TEST_DIR="/tmp/pstree-fork-test"
TEST_CASE=$1

if [ -z $TEST_CASE ]; then
	TEST_CASE="victim"
fi

if [ -z $skip ]; then
	build
	prepare_lowdir $LOWDIR
fi

if [ ! -f $TEST_SRC/static/$TEST_CASE ]; then
	echo -e "\nTest case $TEST_CASE doesn't exist!\n"
	exit
fi

kill_container
create_container $LOWDIR $TEST_DIR

template_cpid=`sudo runc list | grep -v BUNDLE | grep template | awk '{print $2}'`
forked_cpid=`sudo runc list | grep -v BUNDLE | grep forked | awk '{print $2}'`

$PSTREE_HOME/pstree-fork -t $template_cpid -d $forked_cpid
show_pstree

# kick victim to let test go
forked_victim=`ps -ef | grep $forked_cpid | grep victim | awk '{print $2}'`
echo -e "\nSending SIGUSR1 to newly forked process $forked_victim"
kill -SIGUSR1 $forked_victim
