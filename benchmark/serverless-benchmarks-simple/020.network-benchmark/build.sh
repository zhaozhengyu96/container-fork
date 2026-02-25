#!/bin/bash

rm -rf ./env
cp -r ../common_env ./env
docker image rm -f python3.6_020.network-benchmark
docker build --no-cache -t python3.6_020.network-benchmark .
rm -rf ./env
