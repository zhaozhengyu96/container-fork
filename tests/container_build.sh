#!/bin/bash

# run as root
if [ `whoami` = "root" ];then
	echo "root verified"
else
	echo "please run as root"
	exit
fi

# make
make

# clean
rm -rf /template_container /forked_container

# remove running container
runnings=`runc list | grep -v BUNDLE | grep running | awk '{print $1}'`
echo "$runnings"
for running in $runnings; do
	runc kill $running SIGTERM
	# avoid delay of kill
	until [[ `runc list | grep -v BUNDLE | grep $running | awk '{print $3}'` == "stopped" ]]
	do
		echo "waiting kill to be done"
		sleep 0.001
	done
	runc delete $running
done

# remove stopped container
stopped=`runc list | grep -v BUNDLE | grep stopped | awk '{print $1}'`
for id in $stopped; do
	runc delete $id
done

#install dumb-init
download=`which dumb-init`
if [ -z "$download" ]
then
	apt install dumb-init -y
else
	echo "dumb-init already exists"
fi

path=`pwd`

# template-container build
mkdir /template_container
cd /template_container
mkdir rootfs
docker export $(docker create busybox) | tar -C rootfs -xvf - >/dev/null 2>&1
cd $path
cp template_config.json /template_container/config.json
# FIXME:the victim path
cp ../tests/victim /template_container/rootfs/usr/bin/
cp /usr/bin/dumb-init /template_container/rootfs/usr/bin/

# forked-container build
mkdir /forked_container
cd /forked_container
mkdir rootfs
docker export $(docker create busybox) | tar -C rootfs -xvf - >/dev/null 2>&1
cd $path
cp forked_config.json /forked_container/config.json
gcc forked_container_init.c -static -o init
mv init /forked_container/rootfs
cp /usr/bin/dumb-init /forked_container/rootfs/usr/bin/

# run container
cd /template_container
runc run -d template

cd /forked_container
runc run -d forked

# show containers
runc list
