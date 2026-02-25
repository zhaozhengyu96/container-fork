usage() {
    echo "Usage: $0 [baseline] [test_case] [concurrency]"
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

cd ~/paper_perf_test/containerd_bin || exit 1

if [ $# -lt 1 ]; then
    usage
fi

mount | grep overlay | awk '{print $3}' | xargs -r umount


baseline=$1
test_case=$2
concurrency=$3

if [[ "$baseline" == "native" ]]; then
     ./replace_containerd.sh orignal/
     cd ~/paper_perf_test/criu_and_native_test || exit 1
     sleep 5
     ./native.sh "$test_case" "$concurrency"
elif [[ "$baseline" == "criu" ]]; then
     ./replace_containerd.sh criu/
     cd ~/paper_perf_test/criu_and_native_test || exit 1
     sleep 5
     ./criu.sh "$test_case" "$concurrency"
elif [[ "$baseline" == "cntrfork" ]]; then
    ./replace_containerd.sh container_reuse/
    cd ~/paper_perf_test/cntr_fork || exit 1
    sleep 5
    ./run_perf.sh "$test_case" "$concurrency"
elif [[ "$baseline" == "molecule" ]]; then
    ./replace_containerd.sh Molecule/
    cd ~/paper_perf_test/Molecule_simple/functionBench || exit 1
    sleep 5
    ./func_bench.sh "$test_case" "$concurrency"
else
    echo "Error: only support baseline: native, criu, cntrfork, molecule"
    exit 1
fi
