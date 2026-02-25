#!/bin/bash

rm -rf ./env
cp -r ../common_env ./env
docker image rm -f python3.6_411.image-recognition
docker build --no-cache -t python3.6_411.image-recognition .
rm -rf ./env
