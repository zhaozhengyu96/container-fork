#!/bin/bash


if [ $# -ne 1 ]; then
	echo "Usage: $0 [write_percent]";
	exit 1
fi

ulimit -n 1024768

gcc -o big_array_write ./big_array_write.c
cp big_array_write ./pstree-fork/tests/static

cd ./pstree-fork/tests

# bake config
cp configs/template_config.json configs/template_config.json.bak
sed -i -e "s@FIXME@$1@g" configs/template_config.json

./run.sh -s big_array_write

# restore config
cp configs/template_config.json.bak configs/template_config.json
rm configs/template_config.json.bak -rf

