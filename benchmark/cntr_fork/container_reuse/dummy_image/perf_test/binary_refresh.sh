#!/bin/bash
echo "you should first manually make the bianry"

# replace the default binary
service docker stop
service containerd stop
binarys=`which containerd  containerd-shim  containerd-shim-runc-v1  containerd-shim-runc-v2  containerd-stress  ctr  protoc-gen-go-fieldpath runc| paste -d" " -s`
echo $binarys
rm $binarys -rf
hash -r

echo "check again which shows, in case multiple binaries"
which containerd  containerd-shim  containerd-shim-runc-v1  containerd-shim-runc-v2  containerd-stress  ctr  protoc-gen-go-fieldpath runc| paste -d" " -s

# fix the containerd repo path
cd ~/go/src/github.com/containerd/containerd/bin
cp * /usr/bin/

# fix the runc repo path
cp /root/runc/runc /usr/bin

echo "which shows result and updated time"
ls -al `which containerd  containerd-shim  containerd-shim-runc-v1  containerd-shim-runc-v2  containerd-stress  ctr  protoc-gen-go-fieldpath runc`

# update current shell's path cache
hash -r
service containerd start
