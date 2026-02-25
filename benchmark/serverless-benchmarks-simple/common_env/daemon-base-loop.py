# This python file is the runtime for directly startup from `runc run` and call code in /code/index.py
import traceback
import json
import os
import time

import importlib.util
import sys
import base64
import subprocess
import shutil
import signal

func = None
invoke = 0

def signal_handler(sig, frame):
    global invoke
    invoke = 1

def start_faas_server():
    global func
    sys.path.append("/code")
    # prepare /etc/hosts for test case go_etcd
    shutil.copyfile("/env/hosts", "/etc/hosts")

    # load code
    startTime = int(round(time.time() * 1000))
    logf = open("log.txt", "w")
    logf.write("startTime: {}\n".format(startTime))

    if os.environ.get("RUNTIME") == "python":
        if func is None:
            test_case = os.environ.get("TEST_CASE")
            func = importlib.import_module(test_case)
        retTime = int(round(time.time() * 1000))
        logf.write("retTime: {}\n".format(retTime))
        logf.flush()
        func.invokeHandler()
    else:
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

def main():
    signal.signal(signal.SIGUSR1, signal_handler)
    start_faas_server()

if __name__ == '__main__':
    main()

