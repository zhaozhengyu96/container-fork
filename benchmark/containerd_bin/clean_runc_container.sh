#!/bin/bash
# 作用：清理容器相关的。

echo "Stop running containers ..."
containers=$(runc list -q 2>/dev/null | grep -v liu)
for i in $containers; do
	echo $i
	runc kill $i 9 -a
	sleep 0.1
	runc delete $i
done
