#! /bin/bash

curl -X POST --data-binary @test.htm -H "Content-Type: text/html" http://arduino.local/upload?name=test.htm
