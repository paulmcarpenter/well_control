#! /usr/bin/env python3.14

import sys
import urllib.request
import re
import os
from datetime import date
import json

for hostname in ('well',):
    arduino_url = f'http://{hostname}.local'
    logpath = f'logs/{hostname}'

    os.makedirs(f'{logpath}/', exist_ok = True)
    have = []
    if os.path.exists(f'{logpath}/have.txt'):
        with open(f'{logpath}/have.txt', 'r') as fp:
            for line in fp:
                have.append(line.strip())



    def find_csvs(formats, prefix):
        url = f'{arduino_url}/list.json?dir={prefix}'
        print(f'Fetch page {url}')
        try:
            response = urllib.request.urlopen(url)
        except urllib.error.URLError:
            print(f'Cannot open {url}')
        else:
           html = response.read().decode("utf-8")
           j = json.loads(html)

           fmt = formats[0]
           for entry in j['entries']:
               name = entry['name']
               if re.match(f'^{fmt}$', entry['name']):
                   new_prefix = prefix + '/' + name
                   if len(formats) == 1:
                       p = entry['path']
                       if not p in have:
                           yield p
                   else:
                       if not new_prefix in have:
                           for result in find_csvs(formats[1:], new_prefix):
                               yield result

    todays_file = date.today().strftime("/%Y/%m/%d.CSV")
    todays_month_file = date.today().strftime("/%Y/%m/MONTH.CSV")
    print(f'todays_file = {todays_file}')

    for csv in find_csvs(('20[0-9][0-9]', '[0-1][0-9]', '.*\\.CSV'), ''):
        dirs, leafname = csv.rsplit('/',1)
        os.makedirs(f'{logpath}/{dirs}', exist_ok = True)
        print(f'Fetch {csv}')
        with urllib.request.urlopen(f'{arduino_url}/{csv}') as response:
            with open(f'{logpath}/{dirs}/{leafname}', 'wb') as binary_file:
                binary_file.write(response.read())

        # Mark that we have this file
        if csv != todays_file and csv != todays_month_file:
            have.append(csv)
        _, year, month = dirs.rsplit('/')
        prev_year = '/' + str(int(year)-1)
        if not prev_year in have:
            have.append(prev_year)
        if month != '01':
            pm = str(int(month)-1).zfill(2)
            prev_month = '/' + year + '/' + pm
            if not prev_month in have:
                have.append(prev_month)

    # Write out have
    with open(f'{logpath}/have.txt', 'w') as fp:
        for line in have:
            print(line, file=fp)
