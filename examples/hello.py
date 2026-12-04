# A script for the examples to run: omvrun <port> examples/hello.py
import time

for i in range(5):
    print("hello", i)
    time.sleep_ms(200)
