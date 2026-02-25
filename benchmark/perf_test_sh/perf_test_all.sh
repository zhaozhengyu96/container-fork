#!/bin/bash

# Function to replace the containerd binary based on the selected baseline
replace_containerd() {
    cd ~/paper_perf_test/containerd_bin || exit 1
    
    if [[ "$baseline" == "native" ]]; then
        ./replace_containerd.sh orignal/
    elif [[ "$baseline" == "criu" ]]; then
        ./replace_containerd.sh criu/
    elif [[ "$baseline" == "cntrfork" ]]; then
        ./replace_containerd.sh container_reuse/
    elif [[ "$baseline" == "molecule" ]]; then
        ./replace_containerd.sh Molecule/
    else
        echo "Error: only supported baselines: native, criu, cntrfork, molecule"
        exit 1
    fi
}

# Unmount overlay mounts
mount | grep overlay | awk '{print $3}' | xargs -r umount

# Clear running containers in runc
runc list -q | while read -r container; do
    echo "Stopping and removing container: $container"
    runc kill "$container" SIGKILL 2>/dev/null
    runc delete "$container" 2>/dev/null
done

# Define baselines, test cases, and concurrency levels
baselines=("native" "criu" "cntrfork" "molecule")
test_cases_py=("020.network-benchmark" "110.dynamic-html" "210.thumbnailer" "411.image-recognition" "501.graph-pagerank")
test_cases_go=("go_hello-world" "go_json" "go_markdown" "go_goml" "go_tensorflow")
concurrency_list=(1 10 20 30 40 50 60 70 80 90 100 110 120 130 140 150 160 170 180 190 200)

# Iterate over each baseline
for baseline in "${baselines[@]}"; do
    echo "-------- $baseline --------"
    replace_containerd
    
    cd ~/paper_perf_test
    # Run Go-based benchmarks for all baselines except "molecule"
    if [[ "$baseline" != "molecule" ]]; then
        for test_case in "${test_cases_go[@]}"; do
            for concurrency in "${concurrency_list[@]}"; do
                echo "Test baseline: $baseline, $ "
                ./perf_test_base.sh "$baseline" "$test_case" "$concurrency"
            done
        done
    fi

    # Run Python-based benchmarks for all baselines
    for test_case in "${test_cases_py[@]}"; do
        for concurrency in "${concurrency_list[@]}"; do
            ./perf_test_base.sh "$baseline" "$test_case" "$concurrency"
        done
    done
done

