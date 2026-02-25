#!/bin/bash

rm -rf ./env
cp -r ../common_env ./env
docker image rm -f python3.6_501.graph-pagerank
docker build --no-cache -t python3.6_501.graph-pagerank .
rm -rf ./env
