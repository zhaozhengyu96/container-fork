#!/bin/bash
if [ $# -eq 0 ]
then
	echo "Please pass the app name!"
	exit -1
fi

SOURCE_BUNDLE_PATH=~/.base/baseline
TARGET_BUNDLE_PATH=~/.base/spin0
RUNTIME_BUNDLE_PATH=~/.base/container0

RUNTIME_IMAGE=ddnirvana/molecule-ae-python-base-image
TARGET_IMAGE=ddnirvana/molecule-ae-app-$1-ep
SOURCE_IMAGE=ddnirvana/molecule-ae-app-$1-base

docker pull $RUNTIME_IMAGE  #>/dev/null 2>&1
docker pull $SOURCE_IMAGE  #>/dev/null 2>&1
docker pull $TARGET_IMAGE  #>/dev/null 2>&1

sudo rm -rf ~/.base/
mkdir -p ~/.base/container0
mkdir -p ~/.base/spin0
mkdir -p ~/.base/baseline

#sudo rm -rf $TARGET_BUNDLE_PATH/rootfs
#sudo rm -rf $RUNTIME_BUNDLE_PATH/rootfs
#sudo rm -rf $SOURCE_BUNDLE_PATH/rootfs

sudo mkdir -p $TARGET_BUNDLE_PATH/rootfs
sudo mkdir -p $RUNTIME_BUNDLE_PATH/rootfs
sudo mkdir -p $SOURCE_BUNDLE_PATH/rootfs

if [[ ! -f "$TARGET_BUNDLE_PATH/config.json" ]]; then
    echo "Not find config.json. Paste a new one"
    cp configs/spin0/config.json $TARGET_BUNDLE_PATH
fi
if [[ ! -f "$SOURCE_BUNDLE_PATH/config-base.json" ]]; then
    echo "Not find config.json. Paste a new one"
    cp configs/baseline/config.json $SOURCE_BUNDLE_PATH/config-base.json
fi
if [[ ! -f "$RUNTIME_BUNDLE_PATH/config-base.json" ]]; then
    echo "Not find config.json. Paste a new one"
    cp configs/container0/config.json $RUNTIME_BUNDLE_PATH/config-base.json
    cp configs/container0/config-loop.json $RUNTIME_BUNDLE_PATH/config-loop.json
fi

sudo docker export $(sudo docker create "$RUNTIME_IMAGE")  | sudo tar -C $RUNTIME_BUNDLE_PATH/rootfs -xf -
sudo docker export $(sudo docker create "$TARGET_IMAGE")  | sudo tar -C $TARGET_BUNDLE_PATH/rootfs -xf -
sudo docker export $(sudo docker create "$SOURCE_IMAGE")  | sudo tar -C $SOURCE_BUNDLE_PATH/rootfs -xf -
