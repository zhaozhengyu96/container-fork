#!/bin/bash

# 剩下的 baseline
baseline_native=(go_json go_markdown go_tensorflow)
for baseline in "${baseline_native[@]}"; do
    ./perf_test_half.sh native "$baseline"
    sleep 20
done

# 所有 baseline
baseline_cntrfork=(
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
for baseline in "${baseline_cntrfork[@]}"; do
    ./perf_test_half.sh cntrfork "$baseline"
    sleep 20
done

