#!/bin/bash

rm -rf ./env
cp -r ../common_env ./env
docker image rm -f python3.6_210.thumbnailer
docker build --no-cache -t python3.6_210.thumbnailer .
rm -rf ./env
