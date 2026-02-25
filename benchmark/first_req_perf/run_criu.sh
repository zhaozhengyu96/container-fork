#!/bin/bash


if [ $# -ne 1 ]; then
	echo "Usage: $0 [write_percent]";
	exit 1
fi

gcc -o big_array_write ./big_array_write.c

killall -9 big_array_write
rm log.txt /run/image -rf

export WRITE_PERCENT=$1
./big_array_write > log.txt &
pid=$!
echo pid = $pid

sleep 1

mkdir -p /run/image
./criu dump -j -t $pid -D /run/image
sleep 1

./criu lazy-pages -D /run/image &
sleep 1
echo "pid = $pid"
./criu restore --lazy-pages -j -D /run/image -v4 2> criu.log

exit 0
for i in `seq 5`; do
	sleep 1
	kill -SIGUSR1 $pid
done

tmp=`cat criu.log | tail -1 | sed "s/[()]//g" | cut -d' ' -f1 | bc`
criu_time=`echo "scale=2; ($tmp * 1000)/1" | bc`
echo "criu_time= $criu_time (ms)"

tmp=`cat criu.log | grep Preadv | sed "s/[()]//g" | cut -d' ' -f1 | bc`
start_time=`echo "scale=2; ($tmp * 1000)/1" | bc` 
tmp=`cat criu.log | grep Preadv -A1 | tail -1 | sed "s/[()]//g" | cut -d' ' -f1 | bc`
end_time=`echo "scale=2; ($tmp * 1000)/1" | bc` 
load_page_time=`echo "scale=2; ($end_time-$start_time)/1" | bc`
echo "load_page_time= $load_page_time (ms)"

kill -9 $pid
killall -9 criu
cat log.txt
