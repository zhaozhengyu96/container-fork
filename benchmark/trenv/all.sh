#!/bin/bash


for test in 210.thumbnailer 411.image-recognition 501.graph-pagerank go_hello-world go_json go_markdown go_goml go_tensorflow; do
	for con in 40 80 120 160; do
		for i in `seq 4`; do
			echo xxx $test $con $i
			./run_perf.sh $test $con > $test.$con.$i.log
		done
	done
done
