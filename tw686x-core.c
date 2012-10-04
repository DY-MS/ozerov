/*
 *
 * Driver for Techwell TW6864/68 based DVR cards
 *
 * (c) 2009-10 liran <jlee@techwellinc.com.cn> [Techwell China]
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#include <linux/init.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/kmod.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/interrupt.h>
#include <linux/delay.h>
#include <asm/div64.h>
#include <linux/proc_fs.h>

#include "tw686x-reg.h"
#include "tw686x.h"
#include "tw686x-device.h"


MODULE_DESCRIPTION("Driver for tw6864/68 based DVR cards");
MODULE_AUTHOR("liran<jlee@techwellinc.com.cn>");
MODULE_LICENSE("GPL");

unsigned int tw686x_debug;
module_param(tw686x_debug, int, 0644);
MODULE_PARM_DESC(tw686x_debug, "enable debug messages");

unsigned int tw686x_dmamode = TW686X_DMA_MODE_BLOCK;
module_param(tw686x_dmamode, int, 0644);
MODULE_PARM_DESC(tw686x_dmamode, "tw686x dma mode");

unsigned int tw686x_audio = 1;
module_param(tw686x_audio, int, 0644);
MODULE_PARM_DESC(tw686x_audio, "tw686x audio enable");

unsigned int tw686x_audio_rate = TW686X_DEFAULT_AUDIO_RATE;
module_param(tw686x_audio_rate, int, 0644);
MODULE_PARM_DESC(tw686x_audio_rate, "tw686x audio rate");

unsigned int tw686x_enable_msi = 1;
module_param(tw686x_enable_msi, int, 0644);
MODULE_PARM_DESC(tw686x_audio, "tw686x enable msi");

unsigned int tw686x_reset_dma = 1;
module_param(tw686x_reset_dma, int, 0644);
MODULE_PARM_DESC(tw686x_reset_dma, "tw686x reset dma on error");

unsigned int tw686x_bcsi = 0;
module_param(tw686x_bcsi, int, 0644);
MODULE_PARM_DESC(tw686x_bcsi, "tw686x driver for BCSI enable");


static unsigned int tw686x_chipcount = 0;


DEFINE_MUTEX(tw686x_chiplist_lock);
LIST_HEAD(tw686x_chiplist);

static struct proc_dir_entry *tw6869_procfile_dir, *tw6869_procfile_dmareg,
			     *tw6869_procfile_vb;
static int tw6869_procfile_dmareg_read(char *page, char **start, off_t offset,
				int count, int *eof, void *data)
{
	int ret = 0;
	u32 dma_cmd, dma_err, dma_ch_en, dma_conf;
	struct tw686x_chip *chip = data;

	if (offset > 0)
		return 0;
	dma_cmd = tw_read(TW6864_R_DMA_CMD);
	dma_err = tw_read(TW6864_R_DMA_INT_ERROR);
	dma_ch_en = tw_read(TW6864_R_DMA_CHANNEL_ENABLE);
	dma_conf = tw_read(TW6864_R_DMA_CONFIG);
	ret = sprintf(page, "chip %d: dma_cmd=%X dma_err=%X "
			    "dma_ch_en=%X, dma_conf=%X\n",
			    chip->nr, (unsigned int)dma_cmd,
			    (unsigned int)dma_err,
			    (unsigned int)dma_ch_en,
			    (unsigned int)dma_conf);
	return ret;
}


static int tw6869_procfile_dmareg_write(struct file *file, const char *buffer,
					unsigned long count, void *data)
{
	int ch;
	u32 dma_cmd, tmp;
	char tmp_buf[TW6869_PROC_DMA_LEN];
        struct tw686x_chip *chip = data;

	if (count < TW6869_PROC_DMA_LEN)
		return -EFAULT;
	if (copy_from_user(tmp_buf, buffer, TW6869_PROC_DMA_LEN))
                return -EFAULT;
	if (tmp_buf[0] == 'r' && tmp_buf[1] == 'v' && tmp_buf[2] == 'a') {
		spin_lock(&chip->slock);
		dma_cmd = tw_read(TW6864_R_DMA_CMD);
		tw_write(TW6864_R_DMA_CMD, 0);
		tw_write(TW6864_R_DMA_CMD, dma_cmd);
		spin_unlock(&chip->slock);
		return count;
	}
	// s - Stop, r - Reset;
	if (tmp_buf[0] != 'r' && tmp_buf[0] != 's') {
		printk(KERN_INFO "wrong command");
		return -EINVAL;
	}
	// v - Video, a - Audio
	if (tmp_buf[1] != 'a' && tmp_buf[1] != 'v') {
		printk(KERN_INFO "wrong video/audio");
		return -EINVAL;
	}
	// channel number
	if (tmp_buf[2] < '0' || tmp_buf[2] > '9') {
		printk(KERN_INFO "wrong channel");
		return -EINVAL;
	}
	spin_lock(&chip->slock);
	ch = tmp_buf[2] - '0';
	if (tmp_buf[0] == 's') {
		if (tmp_buf[1] == 'a') {
//			chip->aud_dev->dma_started  &= ~(1<<ch);
			tw686x_dev_run_audio(chip->aud_dev, false, ch);
		} else {
//			chip->vid_dev[ch]->dma_started = false;
			tw686x_dev_run(chip->vid_dev[ch], false);
		}
	} else {
		if (tmp_buf[1] == 'a')
			ch += TW686X_AUDIO_BEGIN;
		dma_cmd = tw_read(TW6864_R_DMA_CMD);
		tmp = dma_cmd & ~(1<<ch);
		tw_write(TW6864_R_DMA_CMD, tmp);
		tw_write(TW6864_R_DMA_CMD, dma_cmd);
	}
	spin_unlock(&chip->slock);

        return count;
}


static int tw6869_procfile_vb_read(char *page, char **start, off_t offset,
                                int count, int *eof, void *data)
{
        int ret = 0;
	int i;
        struct tw686x_chip *chip = data;
	struct tw686x_vdev *dev;

        if (offset > 0)
                return 0;
	for (i=0; i<chip->vid_count; i++) {
		dev = chip->vid_dev[i];
		ret += sprintf(page+ret, "video%d: vb_count=%d, vb_lost=%d, "
					 "lastvb_ts=%ld, lastirq_ts=%ld, "
					 "dma_started=%d\n",
				         i, dev->vb_count, dev->vb_lost,
				         dev->lastvb_ts.tv_sec,
				         dev->lastirq_ts.tv_sec,
					 dev->dma_started);
	}
        return ret;
}



void tw686x_dmabuf_free(struct tw686x_chip *chip,
		        struct tw686x_dmabuf *buf)
{
	struct pci_dev *pci = chip->pci;

	if (buf->cpu == NULL)
		return;
	pci_free_consistent(pci, buf->size, buf->cpu, buf->dma);

	dprintk(DPRT_LEVEL0, chip, " dmamem free dma=%lx cpu=%p size=%d\n",
		(unsigned long)buf->dma, buf->cpu, buf->size);

	memset(buf,0,sizeof(*buf));
}

int tw686x_dmabuf_alloc(struct tw686x_chip *chip,
		        struct tw686x_dmabuf *buf,
		        unsigned int size)
{
	struct pci_dev *pci = chip->pci;
	__le32 *cpu;
	dma_addr_t dma = 0;

//	printk(KERN_ERR "IN DMA BUF ALLOC size - %d", size);
	if (buf->cpu != NULL && buf->size < size)
		tw686x_dmabuf_free(chip,buf);
	if (buf->cpu == NULL) {
		size = PAGE_ALIGN(size);
		cpu = pci_alloc_consistent(pci, size, &dma);
		if (cpu == NULL) {
			dprintk(1, chip, "dmamem alloc failed size=%d\n", size);
			return -ENOMEM;
		}
		buf->cpu  = cpu;
		buf->dma  = dma;
		buf->size = size;
		dprintk(DPRT_LEVEL0, chip, "dmamem alloc dma=%lx cpu=%p " 
                        "size=%d\n", (unsigned long)dma, cpu, size);
	}
	memset(buf->cpu,0,buf->size);
	return 0;
}

static void tw686x_shutdown(struct tw686x_chip *chip)
{
	/* Disable Video DMA */
	/* Disable Audio activity */
	/* Disable Interrupts */

	tw686x_dev_uninit(chip);
}


static void tw686x_reset(struct tw686x_chip *chip)
{
	dprintk(1, chip, "%s()\n", __func__);

	tw686x_dev_uninit(chip);
	tw686x_dev_init(chip);
}


static int get_resources(struct tw686x_chip *chip)
{
	if (request_mem_region(pci_resource_start(chip->pci, 0),
			       pci_resource_len(chip->pci, 0),
			       chip->name))
		return 0;

	printk(KERN_ERR "%s: can't get MMIO memory @ 0x%llx\n",
		chip->name, (unsigned long long)pci_resource_start(chip->pci, 0));

	return -EBUSY;
}

static int tw686x_setup(struct tw686x_chip *chip)
{
	struct tw686x_vdev *vdev;
	struct tw686x_adev *adev;
	int i = 0;

	chip->nr = tw686x_chipcount++;
	sprintf(chip->name, "tw6869[%d]", chip->nr);

	mutex_lock(&tw686x_chiplist_lock);
	list_add_tail(&chip->chiplist, &tw686x_chiplist);
	mutex_unlock(&tw686x_chiplist_lock);

	if (get_resources(chip) < 0) {
		printk(KERN_ERR "%s No more PCIe resources for "
		       "subsystem: %04x:%04x\n",
		       chip->name, chip->pci->subsystem_vendor,
		       chip->pci->subsystem_device);

		tw686x_chipcount--;
		return -ENODEV;
	}

	/* PCIe stuff */
	chip->bmmio = ioremap(pci_resource_start(chip->pci, 0),
			      pci_resource_len(chip->pci, 0));

	printk(KERN_INFO "%s: subsystem: %04x:%04x\n",
	       chip->name, chip->pci->subsystem_vendor,
	       chip->pci->subsystem_device);

	chip->vid_count = TW686X_DECODER_COUNT;

	/* init hardware */
	tw686x_reset(chip);
	chip->aud_count = chip->vid_count;
	init_waitqueue_head(&chip->ring_thread_wait);
	atomic_set(&chip->video_users, 0);
	spin_lock_init(&chip->devrun_slock);
	mutex_init(&chip->ring_lock);
	for (i=0; i<chip->vid_count; i++) {
		vdev = kzalloc(sizeof(struct tw686x_vdev), GFP_KERNEL);
		if (vdev == NULL)
			return -ENOMEM;

		vdev->chip = chip;
		vdev->channel_id = i;
		vdev->slock = &chip->slock;
		chip->vid_dev[i]= vdev;

		if (tw686x_video_register(vdev) < 0) {
			printk(KERN_ERR "%s: %s() Failed to register "
			       "video adapters %d\n", chip->name, __func__, i);
			return -ENOMEM;
		}

		if (tw686x_dmabuf_alloc(chip, 
                    &vdev->dma_desc[TW686X_DMA_DESC_P],
                    TW686X_DMA_DESC_LEN) < 0) {
			printk(KERN_INFO "%s: allocate dma p-buffer descriptor "
                               "memory failed\n", chip->name);
			return -ENOMEM;
		}
		if (tw686x_dmabuf_alloc(chip, 
		    &vdev->dma_desc[TW686X_DMA_DESC_B],
		    TW686X_DMA_DESC_LEN) < 0) {
			printk(KERN_INFO "%s: allocate dma b-buffer descriptor "
                               "memory failed\n", chip->name);
			return -ENOMEM;
		}
		tw686x_dev_set_pbdesc(vdev);
	}

	if (tw686x_audio) {
		adev = kzalloc(sizeof(struct tw686x_adev), GFP_KERNEL);
		if (NULL == adev)
			return -ENOMEM;

		adev->chip = chip;
		adev->slock = &chip->slock;
		chip->aud_dev = adev;

		if (tw686x_alsa_create(adev, tw686x_audio_rate) < 0) {
			printk(KERN_ERR "%s: %s() Failed to create "
			       "audio adapter \n", chip->name, __func__);
			kfree( adev );
			chip->aud_dev = NULL;
		}
	}

	return 0;
}

static void tw686x_unregister(struct tw686x_chip *chip)
{
	int i=0;

	release_mem_region(pci_resource_start(chip->pci, 0),
			   pci_resource_len(chip->pci, 0));

/*
	if (chip->vid_count > 0) {
		chip->dma_restart = 0;
		del_timer(&chip->tm_assist);
	}
*/

	for (i=0; i<chip->vid_count; i++)
        	if (chip->vid_dev[i]) {
			tw686x_video_unregister( chip->vid_dev[i] );
			tw686x_dmabuf_free(chip, &chip->vid_dev[i]->dma_desc[TW686X_DMA_DESC_P]);
			tw686x_dmabuf_free(chip, &chip->vid_dev[i]->dma_desc[TW686X_DMA_DESC_B]);
			kfree(chip->vid_dev[i]);
			chip->vid_dev[i] = NULL;
		}

	if (chip->aud_dev) {
		tw686x_alsa_free(chip->aud_dev);
		kfree(chip->aud_dev);
		chip->aud_dev = NULL;
        }

	iounmap(chip->bmmio);
}

static irqreturn_t tw686x_irq(int irq, void *chip_id)
{
	struct tw686x_chip *chip = chip_id;
	struct tw686x_vdev *vdev = NULL;
	struct tw686x_adev *adev = NULL;
	int handled = 0;
	int i;
	u32 dma_status, pb_status, dma_error, dma_cmd;


        spin_lock(&chip->slock);
	dma_status = tw_read(TW6864_R_DMA_INT_STATUS);
	pb_status = tw_read(TW6864_R_DMA_PB_STATUS);
	dma_error = tw_read(TW6864_R_DMA_INT_ERROR);
	dma_cmd = tw_read(TW6864_R_DMA_CMD);


	if ((dma_cmd & TW6864_R_DMA_CMD_RESETALL) && (dma_status || 
                                                      dma_error)) {
//	        spin_lock(&chip->slock);
		if (dma_error & (0xFF << 24)) {
			if (tw686x_reset_dma) {
				tw_write(TW6864_R_DMA_CMD, 0);
				tw_write(TW6864_R_DMA_CMD, dma_cmd);
				printk(KERN_ERR "tw6869 dma error: "
                                       		"chip %d, dma_error %X: "
						"reseting dma",
                                          	chip->nr, dma_error);
			} else {
                                printk(KERN_ERR "tw6869 dma error: "
                                                "chip %d, dma_error %X",
                                                chip->nr, dma_error);
			}

//			spin_lock(&chip->devrun_slock);
//			tw_write(TW6864_R_SYS_SOFT_RST, 0x0F);
//			tw_write(TW6864_R_DMA_CMD, 0);
//			reseted = true;
//			spin_unlock(&chip->devrun_slock);
		}
		for (i=0; i<chip->vid_count; i++) {
			if (dma_status & TW6864_R_DMA_INT_STATUS_DMA(i)) {
				vdev = chip->vid_dev[i];
				tw686x_video_irq(vdev, dma_status, pb_status);
			}
//			vdev = chip->vid_dev[i];
//			if (reseted && vdev->dma_started) {
//	                        spin_lock(&chip->devrun_slock);
//				tw686x_dev_run(vdev, true);
//				spin_unlock(&chip->devrun_slock);
//			}
		}
		for (i=0; i<chip->aud_count; i++) {
			adev = chip->aud_dev;
			if (dma_status & TW6864_R_DMA_INT_STATUS_DMA(i +
                                         TW686X_AUDIO_BEGIN))
				tw686x_alsa_irq(adev, dma_status, pb_status, i);
//			if (reseted && (adev->dma_started & (1<<i))) {
//				printk(KERN_ERR "alsa: dma_started - %X", adev->dma_started);
//                               spin_lock(&chip->devrun_slock);
//                               tw686x_dev_run_audio(adev, true, i);
//                                spin_unlock(&chip->devrun_slock);
//			}
		}

		if (dma_status & TW6864_R_DMA_INT_STATUS_TOUT) {
			printk(KERN_ERR "irq timeout, chip %d, dma_status %X, "
					"dma_error %X, dma_cmd %X", chip->nr,
					dma_status, dma_error, dma_cmd);
			printk(KERN_ERR "std - %X", tw_read(TW6864_R_STDDETECT_0));
			//DMA time out
//			tw686x_video_resetdma(chip, dma_cmd);
			//tw686x_alsa_resetdma(chip, dma_cmd);
		}

		handled = 1;
//		spin_unlock(&chip->slock);
	}
        spin_unlock(&chip->slock);

//    printk(KERN_ERR "exit irq; dma status = %x", tw_read(TW6864_R_DMA_INT_STATUS));

	return IRQ_RETVAL(handled);
}

static int __devinit tw686x_initchip(struct pci_dev *pci_dev,
				     const struct pci_device_id *pci_id)
{
	struct tw686x_chip *chip;
	int err, flags;
	u32 tmp;
	u8  pci_rev, pci_lat;
	char tw6869_procname[32];

	chip = kzalloc(sizeof(*chip), GFP_KERNEL);
	if (chip == NULL)
		return -ENOMEM;

	spin_lock_init(&chip->slock);

#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
	err = v4l2_device_register(&pci_dev->dev, &chip->v4l2_dev);
	if (err < 0)
		goto fail_free;
#endif

	/* pci init */
	chip->pci = pci_dev;
	if (pci_enable_device(pci_dev)) {
		err = -EIO;
		goto fail_unreg;
	}

	if (tw686x_setup(chip) < 0) {
		err = -EINVAL;
		goto fail_unreg;
	}
	if (dma_set_mask(&pci_dev->dev, DMA_BIT_MASK(32))) {
		printk(KERN_ERR "tw6869: No suitable DMA available");
		err = -EINVAL;
                goto fail_unreg;
	}

	/* print pci info */
	pci_read_config_byte(pci_dev, PCI_CLASS_REVISION, &pci_rev);
	pci_read_config_byte(pci_dev, PCI_LATENCY_TIMER,  &pci_lat);
	printk(KERN_INFO "%s: found at %s, bus: %d, rev: %d, irq: %d, "
	       "latency: %d, mmio: 0x%llx\n", chip->name,
	       pci_name(pci_dev), pci_dev->bus->number, pci_rev, pci_dev->irq, pci_lat,
	       (unsigned long long)pci_resource_start(pci_dev, 0));

	pci_set_master(pci_dev);
	if (!pci_dma_supported(pci_dev, 0xffffffff)) {
		printk("%s: Oops: no 32bit PCI DMA ???\n", chip->name);
		err = -EIO;
		goto fail_irq;
	}

	if (tw686x_enable_msi) {
                err = pci_enable_msi(pci_dev);
                if (err)
                        goto fail_irq;
                tmp = tw_read(TW6864_R_DMA_CONFIG);
//                tmp &= 0xFFFFFF00;
                tmp |= 0x2;
                tw_write(TW6864_R_DMA_CONFIG, tmp);
                flags = 0;
	} else {
		flags = IRQF_SHARED;
	}

	err = request_irq(pci_dev->irq, tw686x_irq,
			  flags, chip->name, chip);
	if (err < 0) {
		printk(KERN_ERR "%s: can't get IRQ %d\n",
		       chip->name, pci_dev->irq);
		goto fail_irq;
	}

	// make proc files
	sprintf(tw6869_procname, "tw6869_%d", chip->nr);
	tw6869_procfile_dir = proc_mkdir(tw6869_procname, NULL);
        if (tw6869_procfile_dir == NULL) {
		return -ENOMEM;
        }
	chip->proc_dir = tw6869_procfile_dir;
	// procfile dma status
	tw6869_procfile_dmareg = create_proc_entry("dma_reg", 0666, tw6869_procfile_dir);
	if (tw6869_procfile_dmareg == NULL) {
		remove_proc_entry("dma_reg", NULL);
		printk(KERN_ALERT "Error: Could not initialize /proc/%s/%s\n",
		       tw6869_procname, "dma_reg");
		return -ENOMEM;
	}
	tw6869_procfile_dmareg->read_proc = tw6869_procfile_dmareg_read;
        tw6869_procfile_dmareg->write_proc = tw6869_procfile_dmareg_write;
	tw6869_procfile_dmareg->data = chip;
	// procfile reset dma
//	tw6869_procfile_
	// procfile vb
        tw6869_procfile_vb = create_proc_entry("vb", 0666, tw6869_procfile_dir);
        if (tw6869_procfile_vb == NULL) {
                remove_proc_entry("vb", NULL);
                printk(KERN_ALERT "Error: Could not initialize /proc/%s/%s\n",
                       tw6869_procname, "vb");
                return -ENOMEM;
        }
        tw6869_procfile_vb->read_proc = tw6869_procfile_vb_read;
        tw6869_procfile_vb->data = chip;

#if(LINUX_VERSION_CODE <= KERNEL_VERSION(2,6,30))
	pci_set_drvdata(pci_dev, chip);
#endif

	return 0;

fail_irq:
	tw686x_unregister(chip);
fail_unreg:
#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
	v4l2_device_unregister(&chip->v4l2_dev);
fail_free:
#endif
	kfree(chip);
	return err;
}

static void __devexit tw686x_finichip(struct pci_dev *pci_dev)
{
	char tw6869_procname_dir[32];
#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
	struct v4l2_device *v4l2_dev = pci_get_drvdata(pci_dev);
	struct tw686x_chip *chip = to_tw686x(v4l2_dev);
#else
	struct tw686x_chip *chip = pci_get_drvdata(pci_dev);
#endif

	tw6869_procfile_dir = chip->proc_dir;
	sprintf(tw6869_procname_dir, "tw6869_%d", chip->nr);
	remove_proc_entry("dma_reg", tw6869_procfile_dir);
        remove_proc_entry("vb", tw6869_procfile_dir);
        remove_proc_entry(tw6869_procname_dir, NULL);

	tw686x_shutdown(chip);

	pci_disable_device(pci_dev);
#if(LINUX_VERSION_CODE <= KERNEL_VERSION(2,6,30))
	pci_set_drvdata(pci_dev, NULL);
#endif

	/* unregister stuff */

	free_irq(pci_dev->irq, chip);
	if (tw686x_enable_msi)
		pci_disable_msi(pci_dev);

	mutex_lock(&tw686x_chiplist_lock);
	list_del(&chip->chiplist);
	mutex_unlock(&tw686x_chiplist_lock);

	tw686x_unregister(chip);
#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
	v4l2_device_unregister(v4l2_dev);
#endif
	kfree(chip);
}

static struct pci_device_id tw686x_pci_tbl[] = {
	{
		/* TW6869 */
		.vendor       = 0x1797,
		.device       = 0x6869,
		.subvendor    = PCI_ANY_ID,
		.subdevice    = PCI_ANY_ID,
	}, {
		/* --- end of list --- */
	}
};
MODULE_DEVICE_TABLE(pci, tw686x_pci_tbl);


static pci_ers_result_t tw6869_error_detected(struct pci_dev *dev,
                                              enum pci_channel_state state)
{
        printk(KERN_ERR "tw6869: PCI error\n");
        if (state == pci_channel_io_perm_failure)
                return PCI_ERS_RESULT_DISCONNECT;
        if (state == pci_channel_io_frozen)
                return PCI_ERS_RESULT_NEED_RESET;
        return PCI_ERS_RESULT_CAN_RECOVER;
}

static pci_ers_result_t tw6869_link_reset(struct pci_dev *dev)
{
        printk(KERN_INFO "tw6869: link reset\n");
        return 0;
}

static pci_ers_result_t tw6869_slot_reset(struct pci_dev *dev)
{
        printk(KERN_INFO "tw6869: slot reset\n");
        return 0;
}

static void tw6869_resume(struct pci_dev *dev)
{
        printk(KERN_INFO  "tw6869: resume\n");
}

static struct pci_error_handlers tw6869_errors = {
        .error_detected = tw6869_error_detected,
        .link_reset = tw6869_link_reset,
        .slot_reset = tw6869_slot_reset,
        .resume = tw6869_resume,
};


static struct pci_driver tw686x_pci_driver = {
        .name     = "tw6869",
        .id_table = tw686x_pci_tbl,
        .probe    = tw686x_initchip,
        .remove   = __devexit_p(tw686x_finichip),
        .err_handler = &tw6869_errors,
        /* TODO */
        .suspend  = NULL,
        .resume   = NULL,
};


static int tw686x_init(void)
{
	printk(KERN_INFO "tw6869 driver version %d.%d.%d loaded\n",
	       (TW686X_VERSION_CODE >> 16) & 0xff,
	       (TW686X_VERSION_CODE >>  8) & 0xff,
	       TW686X_VERSION_CODE & 0xff);
	printk(KERN_INFO "tw6869 driver dma_mode=%x, debug=%x, audio_rate=%d\n",
               tw686x_dmamode, tw686x_debug, tw686x_audio_rate);

	return pci_register_driver(&tw686x_pci_driver);
}


static void tw686x_fini(void)
{
	pci_unregister_driver(&tw686x_pci_driver);

	printk(KERN_INFO "tw6869 driver version %d.%d.%d unloaded\n",
	       (TW686X_VERSION_CODE >> 16) & 0xff,
	       (TW686X_VERSION_CODE >>  8) & 0xff,
	       TW686X_VERSION_CODE & 0xff);
}

module_init(tw686x_init);
module_exit(tw686x_fini);
