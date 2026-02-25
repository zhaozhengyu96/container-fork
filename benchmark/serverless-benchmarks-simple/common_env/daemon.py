import traceback
import json
import os
import time
import ol
import uuid
import socket
import array
import subprocess
import shutil
import signal

import importlib.util
import sys
import base64

# pkgs to cache apps's usage
import six
from chameleon import PageTemplate
import cv2
from numpy import matrix, linalg, random
import pyaes

import tornado
import tornado.ioloop
import tornado.web
import tornado.httpserver
import tornado.netutil

file_sock_path = 'fork.sock'
file_sock = None

# global variables:
func = None
invoke = 0

def signal_handler(sig, frame):
    global invoke
    invoke = 1

def start_faas_server(logfork):
    global func
    sys.path.append("/code")

    # load code
    startTime = int(round(time.time() * 1000))
    logf = open("log.txt", "w")
    logf.write("startTime: {}\n".format(startTime))
    logf.flush()

    if os.environ.get("RUNTIME") == "python":
        if func is None:
            test_case = os.environ.get("TEST_CASE")
            func = importlib.import_module(test_case)

        retTime = int(round(time.time() * 1000))
        logf.write("retTime: {}\n".format(retTime))
        logf.flush()
        func.invokeHandler()
    else:  # for golang application
        logf.flush()
        logf.close()
        test_case = os.environ.get("TEST_CASE")
        p = subprocess.Popen(["/code/{}".format(test_case)], shell=True)

    while True:
        global invoke
        time.sleep(1)
        if invoke == 1:
            invoke_start = int(round(time.time() * 1000))
            func.invokeHandler()
            invoke_end = int(round(time.time() * 1000))
            logf.write("invokeTime: {}\n".format(invoke_end - invoke_start))
            logf.flush()
            invoke = 0
    return

# copied from https://docs.python.org/3/library/socket.html#socket.socket.recvmsg
def recv_fds(sock, msglen, maxfds):
    fds = array.array("i")   # Array of ints
    msg, ancdata, flags, addr = sock.recvmsg(msglen, socket.CMSG_LEN(maxfds * fds.itemsize))
    for cmsg_level, cmsg_type, cmsg_data in ancdata:
        if (cmsg_level == socket.SOL_SOCKET and cmsg_type == socket.SCM_RIGHTS):
            # Append data, ignoring any truncated integers at the end.
            fds.frombytes(cmsg_data[:len(cmsg_data) - (len(cmsg_data) % fds.itemsize)])
    return msg, list(fds)


def start_fork_server():
    global file_sock
    global file_sock_path
    # print("daemon.py: start fork server on fd: %d" % file_sock.fileno())
    file_sock.setblocking(True)
    logf = open("fork.txt", "a")

    while True:
        client, info = file_sock.accept()
        _, fds = recv_fds(client, 20, 5)
        pid = os.fork()
        target_fd = fds[0]
        uts_namespace_fd = fds[1]
        pid_namespace_fd = fds[2]
        ipc_namespace_fd = fds[3]
        mnt_namespace_fd = fds[4]

        if pid:
            # the grand-parent process
            # ret, exitcode = os.waitpid(pid, 0)
            # end = time.perf_counter_ns()
            # print('waitpid returns %d %d' % (ret, exitcode))
            # client.sendall(bytes(str(pid), 'utf8'))
            client.close()
            os.close(target_fd)
            os.close(uts_namespace_fd)
            os.close(pid_namespace_fd)
            os.close(ipc_namespace_fd)
            os.close(mnt_namespace_fd)
            os.waitpid(pid, 0)
        else:
            # the parent process
            os.fchdir(target_fd)
            os.chroot(".")
            os.close(target_fd)
            # rv = ol.unshare()
            # assert rv == 0
            rv = ol.setns(uts_namespace_fd)
            assert rv == 0
            rv = ol.setns(pid_namespace_fd)
            assert rv == 0
            rv = ol.setns(ipc_namespace_fd)
            assert rv == 0
            rv = ol.setns(mnt_namespace_fd)
            assert rv == 0
            os.close(uts_namespace_fd)
            os.close(pid_namespace_fd)
            os.close(ipc_namespace_fd)
            os.close(mnt_namespace_fd)
            pid = os.fork()
            if pid:
                # the parent process
                client.sendall(bytes(str(pid), 'utf8'))
                client.close()
                os._exit(0)
            else:
                # the child process
                file_sock.close()
                file_sock = None

                # file_sock_path = 'fork.sock' + '.' + str(os.getpid()) # + '.' + str(uuid.uuid4())
                # file_sock = tornado.netutil.bind_unix_socket(file_sock_path)
                client.close()
                start_faas_server(logf)
                exit()


def main():
    global file_sock
    # print("daemon.py: main")
    file_sock = tornado.netutil.bind_unix_socket(file_sock_path)
    signal.signal(signal.SIGUSR1, signal_handler)
    start_fork_server()

if __name__ == '__main__':
    main()
