#!/bin/bash


# clear build env
rm -rf dummy_image.tar
docker image rm dummy_image
ctr t kill -s 9 dummy
ctr t rm dummy
ctr c rm dummy
ctr i rm docker.io/library/dummy_image:latest

# build image
gcc init.c -static -o init
gcc dummy.c -static -o dummy
docker build -t dummy_image .
docker save -o dummy_image.tar dummy_image

# test image
ctr i import dummy_image.tar
ctr run -d docker.io/library/dummy_image:latest dummy
