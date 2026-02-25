#!/bin/bash

logdir=$1
cd "$logdir" || exit 1  # 进入指定目录，失败则退出

echo "Extracting fork and isolate times from log files in: $logdir"

for file in *.log; do
    fork=$(grep "fork_children spent us:" "$file" | awk -F':' '{print $2}' | tr -d ' \t')
    echo ${fork}
done

echo ""

for file in *.log; do
    isolate=$(grep "isolate_tasks spent us:" "$file" | awk -F':' '{print $2}' | tr -d ' \t')
    echo ${isolate}
done

