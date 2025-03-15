# container reuse

The implementation of container reuse can be easily reproduced based on the methodology described in the paper. As it is tightly coupled with the internal mechanisms of container runtimes, publishing source code would provide limited practical value.
To facilitate comprehension and verification, we have provided precompiled binaries and usage guidelines for our implementation built on containerd 1.7 and runc v1.2.

## Prerequisites

| OS           | Debian GNU/Linux 10 (buster) |
| ------------ | ---------------------------- |
| Kernel       | 5.4.210                      |
| Architecture | x86_64                       |

## Usage
### Install dependencies

- install docker engine
[docker engine](https://docs.docker.com/engine/install/debian/)

### Replace containerd
[bin](container-reuse/bin/containerd/)

### Replace runc
[runc](container-reuse/bin/runc/)
### Test
