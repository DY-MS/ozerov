Release note:
Project: Linux driver for TW6869
Version: 0.1.2

How to build the source code:
        a) Create the directory what you want. Ex: "\home\stchen\project\driver\".
        b) Type "make clean" in the directory. 
        c) Type "make" to make the driver.
        d) Type "make install" to install the driver.
	e) Please check the Makefile for other parameters.

How to install/uninstall the driver:
	a) Type "modprobe tw6869" to load the realtime driver.
	b) Type "modprobe tw6869 switching=1" to load the switching mode driver.
	c) Type "modprobe -r tw6869" to unload the driver.

Updates:
	a) Support kernel version: 3.0.0(2.6.40)
	b) Support realtime and switching mode.
	c) Support the loading parameter to switch the driver mode.
	d) Move the source code out from the "bt8xx" directory.
	e) Rename the driver's name from "bttv" to "tw6869". 
	f) Add some parameter for builder below:
		* make clean
		* make 
		* make install / make uninstall
		* make load / make reload
		* make tar
