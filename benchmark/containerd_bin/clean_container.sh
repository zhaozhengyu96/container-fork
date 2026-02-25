#!/bin/bash
# 作用：清理容器相关的。
set -e

echo "Stop running containers ..."
containers=$(ctr task ls -q)
for i in $containers; do
	ctr t kill -s 9 -a $i
done

sleep 1

for i in $(ctr container ls -q); do
        ctr c delete $i
done
