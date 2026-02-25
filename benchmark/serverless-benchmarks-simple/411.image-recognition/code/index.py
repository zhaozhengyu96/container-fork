import datetime, json, os, uuid
from PIL import Image
import torch
from torchvision import transforms
from torchvision.models import resnet50

def handler():
    return 0


def invokeHandler():
    #startTime = int(round(time() * 1000))
    #ret = handler()
    handler()
    #retTime = int(round(time() * 1000))

    #output = {'results': ret,
    #    'startTime': startTime,
    #    'retTime' : retTime,
    #    'invokeTime': startTime
    #    }
    #logf = open("log.txt", "w")
    #logf.write(str(output))

    #print(output)

if __name__ == "__main__":
    invokeHandler()
