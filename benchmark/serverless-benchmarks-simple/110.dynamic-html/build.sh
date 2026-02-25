#!/bin/bash

rm -rf ./env
cp -r ../common_env ./env
docker image rm -f python3.6_110.dynamic-html
docker build --no-cache -t python3.6_110.dynamic-html .
rm -rf ./env
