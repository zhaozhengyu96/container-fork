#/bin/bash



usage() {
        echo "Usage: $0 [test_case] [concurrency]";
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

if [ $# -ne 2 ]; then
        usage
fi

shellpid=`echo $$`
echo $shellpid >> /sys/fs/cgroup/memory/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/cpu/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/cpuset/cgroup.procs
echo $shellpid >> /sys/fs/cgroup/pids/cgroup.procs
echo $$
cat /proc/self/cgroup

test_case=$1
concurrent=$2

# clean environment
for c in `ctr c ls -q`; do ctr t kill -s 9 $c; done
sleep 1
for c in `ctr c ls -q`; do ctr t rm $c; ctr c rm $c; done

rm /var/lib/cni/networks/redisnet -rf

# prepare env file for ctr run --env-file
if [[ $test_case == go_* ]]; then
	case=`echo "$test_case" | cut -d'_' -f 2`
	echo "RUNTIME=golang" > env_file
	echo "TEST_CASE=$case" >> env_file
else
	echo "RUNTIME=python" > env_file
	echo "TEST_CASE=index2" >> env_file
fi

gcc -o multi_native multi_native.c -lpthread
./multi_native $concurrent $test_case > result

cat result
test_start=`cat result | grep -e "test start" | cut -d' ' -f4`
rm -rf result
sleep 5

for i in `seq 0 $((concurrent-1))`; do
	rootfs=`mount | grep $test_case"_"$i | awk '{print $3}'`
	cat $rootfs/log.txt && echo
	load_code_start=`cat $rootfs/log.txt | grep startTime | cut -d' ' -f 2`
	load_code_end=`cat $rootfs/log.txt | grep retTime | cut -d' ' -f 2`
	echo $((load_code_start - test_start)) $((load_code_end - load_code_start)) $((load_code_end - test_start)) >> result
done

echo "create_time code_load_time total_time(ms)"
cat result
