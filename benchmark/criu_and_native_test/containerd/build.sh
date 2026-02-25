#!/bin/bash
make generate
make BUILDTAGS=no_btrfs
make install
service containerd stop
