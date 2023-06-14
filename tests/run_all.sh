#!/bin/bash

build() {
	# make libcompel
	make -j `nproc` -C $CRIU_SRC

	# clean firstly to avoid using obsolete files (w/o update libcompel)
	make -j `nproc` -C $PSTREE_HOME clean
	make -j `nproc` -C $PSTREE_HOME
}

clean() {
	rm test.log
	rm test.result
}

test_one() {
	retry=100
	result=INVALID
	./run.sh -s $case > test.log 2>&1

	for i in `seq $retry`; do
		grep PASS test.log > /dev/null 2>&1
		if [ $? -eq 0 ]; then
			result=PASS
			break
		fi

		grep -e FAIL -e ERR test.log > /dev/null 2>&1
		if [ $? -eq 0 ]; then
			result=FAIL
			break;
		fi

		sleep 0.1;
	done

	printf "%-30s %s\n" $case $result | tee -a test.result
	rm test.log
}

# should run test as root
if [ `whoami` = "root" ];then
	echo "root verified"
else
	sudo bash -c "$0 $*"
	exit
fi

TEST_SRC=`pwd`
PSTREE_HOME=$TEST_SRC/../
CRIU_SRC=$PSTREE_HOME/../../../
TEST_CASES=`cd $TEST_SRC/static/; ls *.c | sed 's/\.c//g'; cd $TEST_SRC`

clean
build

# run all test cases
for case in $TEST_CASES; do
	test_one
done
