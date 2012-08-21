#!/bin/bash
cd /root/mod_tw6869 &&
make &&
make install &&
modprobe -r tw6869 &&
modprobe tw6869
