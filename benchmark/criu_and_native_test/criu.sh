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

for i in `ctr i ls -q | grep checkpoint`; do
	ctr i rm $i;
done

# cleanup cni network
rm -rf /var/lib/cni/networks/redisnet

# prepare env file for ctr run --env-file
if [[ $test_case == go_* ]]; then
	IMAGE=docker.io/library/go-benchmark:latest
        case=`echo "$test_case" | cut -d'_' -f 2`
        echo "RUNTIME=golang" > env_file
        echo "TEST_CASE=$case" >> env_file
else
	IMAGE=docker.io/library/python3.6_$test_case:latest
        echo "RUNTIME=python" > env_file
        echo "TEST_CASE=index" >> env_file
fi

ctr run -d --env-file ./env_file --cni $IMAGE $test_case /env/dumb-init -- python3 /env/daemon-base-loop.py
# wait for application full launched
sleep 3
ctr c checkpoint --rw --task $test_case checkpoint/$test_case
ctr images ls -q | grep checkpoint

gcc -o multi_restore multi_restore.c -lpthread

./multi_restore $concurrent $test_case > result

for i in `seq $concurrent`; do
	criu_log="/run/containerd_store/io.containerd.runtime.v2.task/k8s.io/restore-$test_case-$i/restore.log"
	tmp=`cat $criu_log | tail -1 | sed "s/[()]//g" | cut -f1 -d' '| bc`
	criu_time=`echo "scale=2; ($tmp * 1000)/1" | bc`
	echo "criu_time$i: $criu_time" >> result
done

cat result
