#!/bin/bash

## This script is used to build Molecule application images
## And upload the docker image into dockerhub

function prepare_img(){
	pushd $2 > /dev/null
	docker build -t deepdrunked/container-fork-ae-app-$1-base:latest .
	docker push deepdrunked/container-fork-ae-app-$1-base:latest

	gcc spin.c -o spin -O2 -static && docker build -t deepdrunked/container-fork-ae-app-$1-ep:latest .
	docker push deepdrunked/container-fork-ae-app-$1-ep:latest

	popd > /dev/null

}

echo "Preparing images for Function-bench Tests"

prepare_img linpack ../linpack
#prepare_img chameleon ../chameleon
#prepare_img matmul ../matmul
#prepare_img pyaes ../pyaes
#prepare_img video-processing ../video_processing
#prepare_img gzip-compression ../gzip_compression

## Prepare template image
pushd ../python-template
docker build -t deepdrunked/container-fork-ae-python-base-image:latest .
docker push deepdrunked/container-fork-ae-python-base-image:latest
popd
