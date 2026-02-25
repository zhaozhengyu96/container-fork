#!/bin/bash
## go setup
goversion=`which go`
if [ -z "$goversion" ] 
then
	echo "no go"
	exit 1
else 
	echo "go exits"
fi


## download containerd
## DONOT EXCHANGE THE ORDER!
mkdir -p $GOPATH/src/github.com/containerd
cd $GOPATH/src/github.com/containerd
git clone https://code.byted.org/maxing.lan/containerd.git
cd $GOPATH/src/github.com/containerd/containerd
make BUILDTAGS=no_btrfs

# download runc
ehco "downloading and compile runc"
cd /root/
git clone https://code.byted.org/maxing.lan/runc.git
cd runc
apt install libseccomp-dev -y
make
