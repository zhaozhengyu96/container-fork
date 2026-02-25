
import datetime, json, os, uuid

# Extract zipped torch model - used in Python 3.8 and 3.9
# The reason is that torch versions supported for these Python
# versions are too large for Lambda packages.

from PIL import Image
import torch
from torchvision import transforms
from torchvision.models import resnet50

SCRIPT_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__)))
model = None

def handler(event):
    pass
