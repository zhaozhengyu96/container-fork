#!/bin/bash

cntr_num=$1
cd ~/paper_perf_test/cntr_fork/container_reuse/dummy_image/perf_test

log_dir=~/paper_perf_test/cntr_reuse/log/$1
mkdir -p $log_dir

for i in {1..5}; do
    echo "Starting iteration $i..."
    ./clean-environment.sh
    wait_time=$((cntr_num / 2))
    wait_time=$1
    sleep $wait_time
    echo "Task count is $task_count, running benchmarks (Iteration $i)..."

    ./vanilla-bench.sh "$cntr_num" > "$log_dir/vanilla-bench_$i.log" 2>&1
    sleep 5
    ./reuse-bench.sh "$cntr_num" > "$log_dir/reuse-bench_$i.log" 2>&1
done
