#!/bin/bash

log_dir=$1  # 传入日志目录

for log_file in "$log_dir"/*.log; do
    num=$(grep -oP 'Time spent of \[dst_ppid:[0-9]+\]\(pstree fork\): \K[0-9]+' "$log_file" | awk '{print $1 / 1000}')
    echo "$num"
done

