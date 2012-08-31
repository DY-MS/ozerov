#!/bin/bash
cd /root/mod_tw6869_copy &&
make &&
make install &&
modprobe -r tw6869 &&
modprobe tw6869
