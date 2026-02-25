#!/bin/bash

# python baseline
baseline_mole=(
    110.dynamic-html
    210.thumbnailer
    411.image-recognition
    501.graph-pagerank
)
for baseline in "${baseline_mole[@]}"; do
    ./perf_test_half.sh molecule "$baseline"
    sleep 10
done
