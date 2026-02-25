#!/bin/bash
## get cnitool
cd /root/
cnitool_exists=`which cnitool`
if [ -z "$cnitool_exists" ]
then
	wget https://github.com/containernetworking/cni/archive/refs/tags/v1.0.1.tar.gz
	tar -zxvf v1.0.1.tar.gz
	cd cni-1.0.1/cnitool/
	go build
	cp cnitool /usr/local/bin
else
	echo "has cni"
fi

## get bridge
cd /root
rm cni-plugins-linux-amd64-v1.0.1.tgz* -rf
wget https://github.com/containernetworking/plugins/releases/download/v1.0.1/cni-plugins-linux-amd64-v1.0.1.tgz
mkdir -p /opt/cni/bin
tar xf cni-plugins-linux-amd64-v1.0.1.tgz -C /opt/cni/bin/

mkdir -p /etc/cni/net.d/
cat > /etc/cni/net.d/10-containerd-net.conflist << EOF
{
 "cniVersion": "0.4.0",
 "name": "redisnet",
 "plugins": [
   {
     "type": "bridge",
     "bridge": "cni0",
     "isGateway": true,
     "ipMasq": true,
     "promiscMode": true,
     "ipam": {
       "type": "host-local",
       "ranges": [
         [{
           "subnet": "10.88.0.0/16"
         }]
       ],
       "routes": [
         { "dst": "0.0.0.0/0" },
         { "dst": "::/0" }
       ]
     }
   }
 ]
}
EOF
