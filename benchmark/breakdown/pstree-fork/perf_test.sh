#!/bin/bash

baseline_mole=(
    020.network-benchmark
    110.dynamic-html
    210.thumbnailer
    411.image-recognition
    501.graph-pagerank
    go_hello-world
    go_json
    go_markdown
    go_goml
    go_tensorflow
)

log_dir=/root/paper_perf_test/breakdown/pstree-fork/log/
mkdir -p $log_dir

cd ~/paper_perf_test/cntr_fork
for baseline in "${baseline_mole[@]}"; do
    mkdir -p $log_dir/$baseline
    sleep 10
    for i in {1..5}; do
        echo "Starting iteration $i..."
        sleep 2
        ./run_perf.sh $baseline 1 > "$log_dir/$baseline/$baseline_pstree_fork_$i.log" 2>&1
        sleep 2 
    done
done

