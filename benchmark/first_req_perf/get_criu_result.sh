#/bin/bash

pid=$1

for i in `seq 5`; do
        sleep 1
        kill -SIGUSR1 $pid
done

sleep 2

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
