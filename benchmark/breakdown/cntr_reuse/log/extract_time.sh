#!/bin/bash

log_dir=$1  # 传入日志目录



for log_file in "$log_dir"/v*.log; do
    num=$(tail -n 1 "$log_file" | grep -oE '[0-9]+\.[0-9]+' | awk '{print $1 * 1000}')
    echo "$num"
done

echo " "

for log_file in "$log_dir"/r*.log; do
    num=$(grep "total time" "$log_file" | awk '{print $3 * 1000}')
    echo "$num"
done
