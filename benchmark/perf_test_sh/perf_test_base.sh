#!/bin/bash

# Function to display usage information
usage() {
    echo "Usage: $0 [baseline] [test_case] [concurrency]"
    echo "  current supported baseline:"
    echo "          native"
    echo "          criu"
    echo "          cntrfork"
    echo "          molecule"
    echo ""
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
if [ $# -lt 3 ]; then
    usage
fi

# Assign arguments to variables
baseline=$1
test_case=$2
concurrency=$3

# Determine the test script based on the baseline
if [[ "$baseline" == "criu" || "$baseline" == "native" ]]; then
    cd ~/paper_perf_test/criu_and_native_test || exit 1
    test_sh="./$baseline.sh"
elif [[ "$baseline" == "cntrfork" ]]; then
    cd ~/paper_perf_test/cntr_fork || exit 1
    test_sh="./run_perf.sh"
elif [[ "$baseline" == "molecule" ]]; then
    cd ~/paper_perf_test/Molecule_simple/functionBench || exit 1
    test_sh="./func_bench.sh"
else
    echo "Error: only support baselines: native, criu, cntrfork, molecule"
    exit 1
fi

# Create log directory
log_dir="/root/paper_perf_test/log/$baseline/$test_case/$concurrency"
mkdir -p "$log_dir"


# Run tests 5 times with the specified concurrency
for i in {0..4}; do
    bash "$test_sh" "$test_case" 1 > /dev/null 2>&1
    sleep 5
    out_log="${test_case}_${baseline}_${concurrency}_${i}.log"
    bash "$test_sh" "$test_case" "$concurrency" > "$log_dir/$out_log"
    sed -i '/^\[liu@, ,/d' "$log_dir/$out_log"
    sleep 10
done

