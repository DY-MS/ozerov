cp ./tw6869.ko /lib/modules/`uname -r`/kernel/drivers/media/video/tw686x
modprobe -r tw6869 --allow-unsupported
cp ./tw6869.ko /lib/modules/`uname -r`/kernel/drivers/media/video/tw686x
modprobe tw6869 tw686x_debug=10 tw686x_dmamode=0x00001 tw686x_audio=1 tw686x_bcsi=1 --allow-unsupported
dmesg
