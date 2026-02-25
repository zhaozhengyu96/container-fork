#!/bin/bash

rm -rf ./env
cp -r ../common_env ./env
docker image rm -f go-benchmark
docker build --no-cache -t go-benchmark .
rm -rf ./env
