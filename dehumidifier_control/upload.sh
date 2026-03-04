#! /bin/bash

curl -X POST --data-binary @index.htm -H "Content-Type: text/html" http://arduino.local/upload?name=index.htm
# curl -X POST --data-binary @app.css -H "Content-Type: text/html" http://arduino.local/upload?name=app.css
