#!/bin/bash

# kill docker, ctr, and runc containers
for c in `docker ps -a -q`; do docker kill $c; done
for c in `ctr c ls -q`; do ctr t kill -s 9 $c; done
sleep 1
for c in `ctr c ls -q`; do ctr t rm $c; ctr c rm $c; done
for c in `runc list -q`; do runc delete -f $c; done

# build docker images
for f in `find . -name build.sh`; do
	cd `dirname $f`
	./build.sh
	cd -
done

# export docker image to containerd
for i in `docker image ls | grep -e python3.6 -e go-benchmark -e base-image| awk '{print $1}'`; do
	image=`ctr image ls -q | grep $i`
	ctr image rm $image
	docker save $i -o /run/tmp.tar
	ctr image import /run/tmp.tar
	rm /run/tmp.tar -rf
done

# delete all sha256:xxx
ctr i ls -q | grep sha256 | xargs -I % ctr i rm %
