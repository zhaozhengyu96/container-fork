#!/bin/bash
set -x
cd tests
make
sudo ./container_build.sh
sleep 1
sudo ./show_pstree.sh

cd ..
forked_containerid=`sudo runc list | grep -v BUNDLE | grep forked | awk '{print $2}'`
template_containerid=`sudo runc list | grep -v BUNDLE | grep template | awk '{print $2}'`
make
sudo ./pstree-fork -t $template_containerid -d $forked_containerid

cd tests
./show_pstree.sh
