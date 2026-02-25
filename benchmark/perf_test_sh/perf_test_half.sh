#!/bin/bash

# Function to replace the containerd binary based on the selected baseline
replace_containerd() {
    cd ~/paper_perf_test/containerd_bin || exit 1

    if [[ "$baseline" == "native" ]]; then
	echo "replace native contianerd bin"
        ./replace_containerd.sh orignal/
    elif [[ "$baseline" == "criu" ]]; then
	echo "replace criu containerd bin"
        ./replace_containerd.sh criu/
    elif [[ "$baseline" == "cntrfork" ]]; then
	echo "replace cntrfork containerd bin"
        ./replace_containerd.sh container_reuse/
    elif [[ "$baseline" == "molecule" ]]; then
	echo "replace molecule containerd bin"
        ./replace_containerd.sh Molecule/
    else
        echo "Error: only supported baselines: native, criu, cntrfork, molecule"
        exit 1
    fi
}


usage() {
    echo "Usage: $0 [baseline] [test_case]"
    echo "  current supported baseline:"
    echo "          native"
    echo "          criu"
    echo "          cntrfork"
    echo "          molecule"
    echo " "
    echo "  current supported test cases:"
    echo "          020.network-benchmark"
    echo "          110.dynamic-html"
    echo "          210.thumbnailer"
    echo "          411.image-recognition"
    echo "          501.graph-pagerank"
    echo "          go_hello-world"
    echo "          go_json"
    echo "          go_markdown"
    echo "          go_goml"
    echo "          go_tensorflow"
    exit 1
}

# Ensure at least 3 arguments are provided
if [ $# -lt 2 ]; then
    usage
fi

# Unmount overlay mounts
mount | grep overlay | awk '{print $3}' | xargs -r umount

# Clear running containers in runc
runc list -q | while read -r container; do
    echo "Stopping and removing container: $container"
    runc kill "$container" SIGKILL 2>/dev/null
    runc delete "$container" 2>/dev/null
done

# Define baselines, test cases, and concurrency levels
baseline=$1
test_case=$2
concurrency_list=(1 20 40 60 80 100 120 140 160 180 200)

# Iterate over each baseline

replace_containerd

cd ~/paper_perf_test

for concurrency in "${concurrency_list[@]}"; do
    echo "Baseline: $baseline, Test_case: $test_case, Concurrency: $concurrency"
    ./perf_test_base.sh "$baseline" "$test_case" "$concurrency"
done
