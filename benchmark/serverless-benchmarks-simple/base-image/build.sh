#!/bin/bash

rm -rf ./env
cp -r ../common_env ./env
docker image rm -f base-image
docker build --no-cache -t base-image .
rm -rf ./env
