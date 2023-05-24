#!/bin/bash

build() {
	# make libcompel
	make -j `nproc` -C $CRIU_SRC

	# clean firstly to avoid using obsolete files (w/o update libcompel)
	make clean
	make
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
	cp $TEST_SRC/template_config.json config.json
	cp $TEST_SRC/victim rootfs/usr/bin/
	cp /usr/bin/dumb-init rootfs/usr/bin/
	runc run -d template

	# prepare rootfs for forked-container
	cd $testdir
	mkdir forked_container
	cd forked_container
	mkdir upper work rootfs
	mount -t overlay overlay -o lowerdir=$lowdir,upperdir=./upper,workdir=./work ./rootfs
	cp $TEST_SRC/forked_config.json config.json
	cp /usr/bin/dumb-init rootfs/usr/bin/
	runc run -d forked

	# show containers
	runc list
	cd $oldpath
}

show_pstree() {
	if [ $template_cpid -ne 0 ]; then
		pstree -p $template_cpid
	fi

	if [ $forked_cpid -ne 0 ]; then
		pstree -p $forked_cpid
	fi
}


# should run test as root
if [ `whoami` = "root" ];then
	echo "root verified"
else
	sudo bash -c ./run.sh
	exit
fi

PSTREE_HOME=`pwd`
CRIU_SRC=$PSTREE_HOME/../../../
TEST_SRC=$PSTREE_HOME/tests

LOWDIR="/tmp/busybox-rootfs"
TEST_DIR="/tmp/pstree-fork-test"

build
kill_container
prepare_lowdir $LOWDIR
create_container $LOWDIR $TEST_DIR

# wait util template processes are fully started
sleep 1

template_cpid=`sudo runc list | grep -v BUNDLE | grep template | awk '{print $2}'`
forked_cpid=`sudo runc list | grep -v BUNDLE | grep forked | awk '{print $2}'`

./pstree-fork -t $template_cpid -d $forked_cpid
show_pstree
