#! /usr/bin/env python3

import urllib.request
from html.parser import HTMLParser
import re
import os
from datetime import date


def get_links_from(url):
    class LinkParser(HTMLParser):
        def __init__(self):
            super().__init__()
            self.links = []

        def handle_starttag(self, tag, attrs):
            if tag == "a":
                for attr, value in attrs:
                    if attr == "href":
                        self.links.append(value)

    with urllib.request.urlopen(url) as response:
       html = response.read().decode("utf-8")

    # Parse the HTML
    parser = LinkParser()
    parser.feed(html)
    return parser.links


os.makedirs('logs/', exist_ok = True)
have = []
if os.path.exists('logs/have.txt'):
    with open('logs/have.txt', 'r') as fp:
        for line in fp:
            have.append(line.strip())

def find_csvs(url, formats, prefix):
    print(f'Fetch page {url}')
    fmt = formats[0]
    for link in get_links_from(url):
        l = link.split('/')
        if len(l) >= 2 and re.match(f'^{fmt}$', l[-1]):
            val = l[-1]
            new_prefix = prefix + '/' + val
            #print(f'Check {new_prefix} in {have}')
            if not new_prefix in have:
                if len(formats) == 1:
                    yield val
                else:
                    if not new_prefix in have:
                        for rest in find_csvs(url + '/' + val, formats[1:], new_prefix):
                            yield val + '/' + rest

arduino_url = 'http://192.168.10.232'

todays_file = date.today().strftime("/%Y/%m/%d.CSV")
print(f'todays_file = {todays_file}')

for csv in find_csvs(arduino_url, ('20[0-9][0-9]', '[0-1][0-9]', '[0-2][0-9]\.CSV'), ''):
    dirs, leafname = csv.rsplit('/',1)
    os.makedirs(f'logs/{dirs}', exist_ok = True)
    print(f'Fetch {csv}')
    with urllib.request.urlopen(f'{arduino_url}/{csv}') as response:
        with open(f'logs/{dirs}/{leafname}', 'wb') as binary_file:
            binary_file.write(response.read())

    # Mark that we have this file
    full_csv = f'/{csv}'
    if full_csv != todays_file:
        have.append(full_csv)
    year, month = dirs.rsplit('/')
    prev_year = '/' + str(int(year)-1)
    if not prev_year in have:
        have.append(prev_year)
    if month != '01':
        pm = str(int(month)-1).zfill(2)
        prev_month = '/' + year + '/' + pm
        if not prev_month in have:
            have.append(prev_month)

# Write out have
with open('logs/have.txt', 'w') as fp:
    for line in have:
        print(line, file=fp)



            



            


