#!/bin/bash


for t in 110.dynamic-html 210.thumbnailer 411.image-recognition 501.graph-pagerank; do
	for c in 40 80 120 160; do
		for i in 1 2 3 4; do
			./func_bench.sh $t $c > test.$t.$c.$i.log
		done
	done
done
