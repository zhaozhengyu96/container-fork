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
# graceful shutdown
runc kill template SIGTERM
runc kill forked SIGTERM

# to avoid delay of kill
sleep 1
runc delete template
runc delete forked

#install dumb-init
apt install dumb-init -y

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
