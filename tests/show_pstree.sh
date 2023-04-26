#!/bin/bash
set -x
forked_containerid=`sudo runc list | grep -v BUNDLE | grep forked | awk '{print $2}'`
pstree -p $forked_containerid

template_containerid=`sudo runc list | grep -v BUNDLE | grep template | awk '{print $2}'`
if [ $template_containerid -ne 0 ]
then
	pstree -p $template_containerid
fi
