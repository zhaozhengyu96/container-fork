#!/bin/bash
# 作用：清理容器相关的。
set -e

if [ $# -ne 1 ]; then
	echo "input binary dir"
	exit
fi

bin_path=$1

echo "Stop running containers ..."
containers=$(ctr task ls -q)
for i in $containers; do
	ctr t kill -s 9 -a $i
done

sleep 1

echo "Remove containers ..."
for i in $(ctr container ls -q); do
        ctr container delete $i
done

sleep 2

echo "Replace containerd ..."
systemctl stop containerd.service
cp $bin_path/* /root/tce/containerd/bin
systemctl restart containerd.service
