#!/bin/bash
set -x

# make libcompel
make -j `nproc` -C ../../../
cd tests

make clean
make
sudo ./container_build.sh
sleep 1
sudo ./show_pstree.sh

cd ..
forked_containerid=`sudo runc list | grep -v BUNDLE | grep forked | awk '{print $2}'`
template_containerid=`sudo runc list | grep -v BUNDLE | grep template | awk '{print $2}'`

# clean firstly to avoid using obsolete pstree-fork (w/o update libcompel)
make clean
make
sudo ./pstree-fork -t $template_containerid -d $forked_containerid

cd tests
./show_pstree.sh
