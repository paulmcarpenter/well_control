#! /usr/bin/env python3
import json
import time
from urllib.request import urlopen

url = "http://192.168.10.233/status.json"

sum_depth = 0
num_depth = 0

try:
    while True:
        with urlopen(url) as response:
            data = json.load(response)

        depth = float(data['depth'])
        sum_depth += depth
        num_depth += 1
        avg_depth = sum_depth / num_depth
        print(f'\r                       ', end='')
        print(f'\r{avg_depth:.3f}', end="", flush=True)
        time.sleep(1)
except KeyboardInterrupt:
    print()

