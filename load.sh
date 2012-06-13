sudo cp ./tw6869.ko /lib/modules/`uname -r`/kernel/drivers/media/video/tw686x
sudo modprobe -r tw6869
sudo cp ./tw6869.ko /lib/modules/`uname -r`/kernel/drivers/media/video/tw686x
sudo modprobe tw6869 tw686x_debug=10 tw686x_dmamode=0x00001 tw686x_audio=1
dmesg
