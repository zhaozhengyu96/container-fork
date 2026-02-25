#!/bin/bash

# clean-stage: remove all task, container
echo -e "\n\n--- clean-stage ---\n\n"

containers=`ctr c ls | grep -v CONTAINER | awk '{print $1}'`
for container in $containers; do
        ctr t kill -s 9 $container
done

# wait all container are killed
sleep 1

for container in $containers; do
        ctr t rm $container
        ctr c rm $container
done

# clear cni network
rm /var/lib/cni/networks/redisnet -rf

# check clean
ctr t ls
ctr c ls


# prebuild: prepare overlayfs and create/recycle containers
echo -e "\n\n--- prebuild: starting busybox and find its snappshotter ---\n\n"

busyboximage=`ctr i ls | grep "docker.io/library/busybox:latest"`
if [ -z "$busyboximage" ]
then
	ctr i pull docker.io/library/busybox:latest
fi

# run busybox to find lowerdir in mount command result
ctr run -d docker.io/library/busybox:latest busybox
lowerdir=`mount | grep busybox | grep overlay | awk '{print $NF}' | cut -d ',' -f 3 | cut -d '=' -f 2`
echo "busybox lowerdir ="$lowerdir

# stop new created busybox container
ctr t kill -s 9 busybox
sleep 1
ctr t rm busybox
ctr c rm busybox


# parepare dummy binary for busybox snapshotter
cd ../
gcc init.c -static -o init
gcc dummy.c -static -o dummy

# copy
rm $lowerdir/dummy -rf
rm $lowerdir/init -rf
cp dummy $lowerdir
cp init $lowerdir

# repare dummy rootfs
dummy_rootfs=/root/dummy_rootfs
umount $dummy_rootfs
rm -rf $dummy_rootfs
mkdir -p $dummy_rootfs
mount --bind $dummy_rootfs $dummy_rootfs
cp dummy $dummy_rootfs
cp init $dummy_rootfs
cd $dummy_rootfs
# create dir for move mount & priovt_root
mkdir home proc sys run dev

# kill zombie containerd-shim
zombies=`ps -ef | grep containerd-shim | grep -v grep | awk '{print $2}'`
for zombie in $zombies; do
	if [ -z "$zombie" ]
	then
		echo "no zombie-containerd-shim"
	else
		kill -9 $zombie
	fi
done

echo -e "\n\n!!!NOTICE:"
echo -e "\tDestroy netns is time consuming, using 'top -d 1' to wait"
echo -e "\tfalcon-agent and kworker-netns become inactive (about 2-3 min)."
echo -e "\tOtherwise, the performance result is incorrect!!!\n\n"
