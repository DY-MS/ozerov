/*
 *
 * Driver for Techwell TW6864/68 based DVR cards
 *
 * (c) 2009-10 liran <jlee@techwellinc.com.cn> [Techwell China]
 * 2012 Leonid Moiseev <Leonid.Moiseev@tns-global.ru>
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
#include <linux/aer.h>
#include <asm/div64.h>
#include <linux/proc_fs.h>
#include <linux/pci.h>

#include "tw686x-reg.h"
#include "tw686x.h"
#include "tw686x-device.h"


MODULE_DESCRIPTION("Driver for tw6869 based DVR cards");
MODULE_AUTHOR("Leonid Moiseev <Leonid.Moiseev@tns-global.ru>, "
	      "liran<jlee@techwellinc.com.cn>");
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
MODULE_PARM_DESC(tw686x_enable_msi, "tw686x enable msi");

unsigned int tw686x_reset_dma = 1;
module_param(tw686x_reset_dma, int, 0644);
MODULE_PARM_DESC(tw686x_reset_dma, "tw686x reset dma on error");

unsigned int tw686x_bs_on_frames = 0;
module_param(tw686x_bs_on_frames, int, 0644);
MODULE_PARM_DESC(tw686x_bs_on_frames, "number of bad frames to turn on blue screen, 0 - disable this feature");

unsigned int tw686x_bs_off_frames = 0;
module_param(tw686x_bs_off_frames, int, 0644);
MODULE_PARM_DESC(tw686x_bs_off_frames, "number of good frames to turn off blue screen, 0 - disable this feature");

unsigned int tw686x_bs_inc_coef = 1;
module_param(tw686x_bs_inc_coef, int, 0644);
MODULE_PARM_DESC(tw686x_bs_inc_coef, "incrementation value for bad video frames");

unsigned int tw686x_bcsi = 0;
module_param(tw686x_bcsi, int, 0644);
MODULE_PARM_DESC(tw686x_bcsi, "tw686x driver for BCSI enable");


static unsigned int tw686x_chipcount = 0;


DEFINE_MUTEX(tw686x_chiplist_lock);
LIST_HEAD(tw686x_chiplist);

static struct proc_dir_entry *tw6869_procfile_dir, *tw6869_procfile_dmareg,
			     *tw6869_procfile_vb, *tw6869_procfile_audio,
			     *tw6869_procfile_dmares, *tw6869_procfile_std,
			     *tw6869_procfile_bs, *tw6869_procfile_debug;


static int proc_show_dmareg(struct seq_file *m, void *v)
{
        u32 dma_cmd, dma_err, dma_ch_en, dma_conf;
	struct tw686x_chip *chip = PDE_DATA(file_inode(m->file));

        dma_cmd = tw_read(TW6864_R_DMA_CMD);
        dma_err = tw_read(TW6864_R_DMA_INT_ERROR);
        dma_ch_en = tw_read(TW6864_R_DMA_CHANNEL_ENABLE);
        dma_conf = tw_read(TW6864_R_DMA_CONFIG);
        seq_printf(m, "tw6869[%d]: dma_cmd=%X dma_err=%X "
                             "dma_ch_en=%X, dma_conf=%X\n",
                             chip->nr, (unsigned int)dma_cmd,
                             (unsigned int)dma_err,
                             (unsigned int)dma_ch_en,
                             (unsigned int)dma_conf);
        return 0;
}

static int proc_open_dmareg(struct inode *inode_ptr, struct file *file)
{
        return single_open(file, proc_show_dmareg, NULL);
}


static ssize_t proc_write_dmareg(struct file *file, const char __user *buffer,
					size_t count, loff_t *loff)
{
	int ch;
	u32 dma_cmd, tmp;
	unsigned long flags;
	int i;
	char tmp_buf[TW6869_PROC_DMA_LEN];
        struct tw686x_chip *chip = PDE_DATA(file_inode(file));

	if (count < TW6869_PROC_DMA_LEN)
		return -EFAULT;
	if (copy_from_user(tmp_buf, buffer, TW6869_PROC_DMA_LEN))
                return -EFAULT;
	// reset chip
	if (tmp_buf[0] == 'r' && tmp_buf[1] == 'v' && tmp_buf[2] == 'a') {
		printk(KERN_INFO "tw6869[%d]: rva", chip->nr);
		spin_lock_irqsave(&chip->slock, flags);
		dma_cmd = tw_read(TW6864_R_DMA_CMD);
		tmp = dma_cmd & ~(0xFF);
		tw_write(TW6864_R_DMA_CMD, tmp);
		tw_write(TW6864_R_DMA_CMD, dma_cmd);
		spin_unlock_irqrestore(&chip->slock, flags);
		for (i=0; i<chip->vid_count; i++) {
			do_gettimeofday(&chip->vid_dev[i]->last_reset_time);
		}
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
	switch (tmp_buf[0]) {
	case 's':
		if (tmp_buf[1] == 'a') {
//			chip->aud_dev->dma_started  &= ~(1<<ch);
			tw686x_dev_run_audio(chip->aud_dev, false, ch);
		} else {
//			chip->vid_dev[ch]->dma_started = false;
			tw686x_dev_run(chip->vid_dev[ch], false);
		}
		break;
	case 'r':
		if (tmp_buf[1] == 'a')
			ch += TW686X_AUDIO_BEGIN;
		dma_cmd = tw_read(TW6864_R_DMA_CMD);
		tmp = dma_cmd & ~(1<<ch);
		tw_write(TW6864_R_DMA_CMD, tmp);
		tw_write(TW6864_R_DMA_CMD, dma_cmd);
		break;
	}
        spin_unlock(&chip->slock);
        return count;
}


static const struct file_operations proc_dmareg_fops = {
        .open = proc_open_dmareg,
        .read = seq_read,
        .write = proc_write_dmareg,
        .release = single_release
};



static int proc_show_vb(struct seq_file *m, void *v)
{
        struct tw686x_chip *chip = PDE_DATA(file_inode(m->file));
        int i;
        struct tw686x_vdev *dev;

        for (i=0; i<chip->vid_count; i++) {
                dev = chip->vid_dev[i];
                tw686x_video_status(dev);
                seq_printf(m, "video%d: vb_count=%d, vb_lost=%d, "
                              "lastvb_ts=%ld, lastirq_ts=%ld, "
                              "vid_status=%X, "
                              "bs_state=%d, bs_frames_count=%ld, "
                              "dma_started=%d\n",
                              (chip->nr * 8) + i, dev->vb_count,
                              dev->vb_lost, dev->lastvb_ts.tv_sec,
                              dev->lastirq_ts.tv_sec,
                              dev->vstatus,
                              dev->bs_state, dev->bs_frames_count,
                              dev->dma_started);
        }
        return 0;
}


static int proc_open_vb(struct inode *inode_ptr, struct file *file)
{
        return single_open(file, proc_show_vb, NULL);
}


static ssize_t proc_write_vb(struct file *file, const char __user *buffer,
                                    size_t count, loff_t *loff)
{
        struct tw686x_chip *chip = PDE_DATA(file_inode(file));
        long value = simple_strtol(buffer, NULL, 10);

	if (value <= 0) {
		printk(KERN_ERR "wrong value\n");
		return -EINVAL;
	}

	spin_lock(&chip->bs_slock);
	chip->bs_sleep_sec = value;
	spin_unlock(&chip->bs_slock);

        return count;
}

static const struct file_operations proc_vb_fops = {
        .open = proc_open_vb,
        .read = seq_read,
        .write = proc_write_vb,
        .release = single_release
};


static int proc_show_audio(struct seq_file *m, void *v)
{
        struct tw686x_chip *chip = PDE_DATA(file_inode(m->file));

        int i;
        struct timeval time;
        struct tw686x_adev *dev;

        dev = chip->aud_dev;
        do_gettimeofday(&time);
        for (i=0; i<chip->aud_count; i++) {
                seq_printf(m, "audio%d: time=%ld.%d, "
                                         "period_elapsed_count=%lld\n",
                                         (chip->nr * 8) + i,
                                         time.tv_sec, (int)(time.tv_usec/1000),
                                         dev->period_elapsed_count[i]);
        }
        return 0;
}


static int proc_open_audio(struct inode *inode_ptr, struct file *file)
{
        return single_open(file, proc_show_audio, NULL);
}


static const struct file_operations proc_audio_fops = {
        .open = proc_open_audio,
        .read = seq_read,
        .release = single_release
};



static int proc_show_std(struct seq_file *m, void *v)
{
        struct tw686x_chip *chip = PDE_DATA(file_inode(m->file));

        int i;
        u32 std;
        struct tw686x_vdev *dev;

        for (i=0; i<chip->vid_count; i++) {
                dev = chip->vid_dev[i];
                tw686x_video_status(dev);
                if (i < 4)
                        std = tw_read(TW6864_R_CHANNEL(TW6864_R_STANDARD_0, i));
                else
                        std = tw_read(TW6864_R_CHANNEL(TW6869_R_STANDARD_4, i-4));
                std = std >> 4;
                seq_printf(m, "video%d: std=%d\n", (chip->nr * 8) + i, std);
        }

        return 0;
}


static int proc_open_std(struct inode *inode_ptr, struct file *file)
{
        return single_open(file, proc_show_std, NULL);
}


static ssize_t proc_write_std(struct file *file, const char __user *buffer,
                                     size_t count, loff_t *loff)
{
        struct tw686x_chip *chip = PDE_DATA(file_inode(file));
        long value = simple_strtol(buffer, NULL, 10);
	int ch, std, std_cur;

        if (value < 1 || value > 72) {
                printk(KERN_ERR "wrong value\n");
                return -EINVAL;
        }
	ch = value/10;
	std = value % 10;
	if (std !=0 && std != 1 && std != 2) {
		printk(KERN_ERR "wrong standart\n");
		return -EINVAL;
	}
        printk(KERN_INFO "tw6869[%d]: video%d: setting std=%d\n",
                         chip->nr, chip->nr*8 + ch, std);
	if (ch < 4) {
		std_cur = tw_read(TW6864_R_CHANNEL(TW6864_R_STANDARD_0, ch));
		std_cur &= ~(0x7);
		std_cur |= std;
		tw_write(TW6864_R_CHANNEL(TW6864_R_STDDETECT_0, ch),
					  0x80 | std);
		tw_write(TW6864_R_CHANNEL(TW6864_R_STANDARD_0, ch), std_cur);
	} else {
                std_cur = tw_read(TW6864_R_CHANNEL(TW6869_R_STANDARD_4, ch));
                std_cur &= ~(0x7);
                std_cur |= std;
		tw_write(TW6864_R_CHANNEL(TW6869_R_STDDETECT_4, ch-4), 0x80 | std);
                tw_write(TW6864_R_CHANNEL(TW6869_R_STANDARD_4, ch-4), std_cur);
	}

        return count;
}


static const struct file_operations proc_std_fops = {
        .open = proc_open_std,
        .read = seq_read,
        .write = proc_write_std,
        .release = single_release
};



static int proc_show_dmares(struct seq_file *m, void *v)
{
        struct tw686x_chip *chip = PDE_DATA(file_inode(m->file));

        int i;
        struct tw686x_vdev *dev;

        for (i=0; i<chip->vid_count; i++) {
                dev = chip->vid_dev[i];
                seq_printf(m, "video%d: dma_reset=%d, "
                                         "last_reset_time=%ld, bs_state=%d, "
                                         "dma_errors=%ld, dma_started=%d\n",
                                         (chip->nr * 8) + i,
                                         dev->dma_reset,
                                         dev->last_reset_time.tv_sec,
                                         dev->bs_state,
                                         dev->dma_err_count,
                                         dev->dma_started);
        }
        return 0;
}


static int proc_open_dmares(struct inode *inode_ptr, struct file *file)
{
        return single_open(file, proc_show_dmares, NULL);
}

 
static ssize_t proc_write_dmares(struct file *file, const char __user *buffer,
                                        size_t count, loff_t *loff)
{
        struct tw686x_chip *chip = PDE_DATA(file_inode(file));
	int ch, dma_res;
        long value = simple_strtol(buffer, NULL, 10);

	if (value < 0 || value > 71) {
		printk(KERN_ERR "wrong value\n");
		return -EINVAL;
        }
        ch = value/10;
        dma_res = value % 10;

	if (dma_res != 0 && dma_res != 1) {
		printk(KERN_ERR "wrong value for dma_reset\n");
		return -EINVAL;
	}
	printk(KERN_INFO "tw6869[%d]: video%d: setting dma_reset=%d\n",
			 chip->nr, ch, dma_res);
	chip->vid_dev[ch]->dma_reset = dma_res;
	
        return count;
}


static const struct file_operations proc_dmares_fops = {
        .open = proc_open_dmares,
        .read = seq_read,
        .write = proc_write_dmares,
        .release = single_release
};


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



static int proc_show_bs(struct seq_file *m, void *v)
{
        seq_printf(m, "tw686x_bs_on_frames=%d, tw686x_bs_off_frames=%d, "
                            "tw686x_bs_inc_coef=%d\n",
                            tw686x_bs_on_frames, tw686x_bs_off_frames,
                            tw686x_bs_inc_coef);

        return 0;
}


static int proc_open_bs(struct inode *inode_ptr, struct file *file)
{
        return single_open(file, proc_show_bs, NULL);
}

 
static ssize_t proc_write_bs(struct file *file, const char __user *buffer,
				    size_t count, loff_t *loff)
{
	unsigned int bs_on_frames, bs_off_frames, bs_inc_coef;

	if (sscanf(buffer, "%u %u %u", &bs_on_frames, &bs_off_frames,
		   &bs_inc_coef) != 3) {
		printk(KERN_ERR "wrong bs values\n");
		return -EINVAL;
	}

	if (!bs_inc_coef) {
		printk(KERN_ERR "bs_inc_coef should be > 0\n");
		return -EINVAL;
	}

	// 2 seconds to show bs
	if (bs_on_frames < bs_inc_coef * 50) {
		printk(KERN_ERR "bs_on_frames too low\n");
		return -EINVAL;
	}

	// 1 second to turn off bs
	if (bs_off_frames < 25) {
		printk(KERN_ERR "bs_off_frames too low\n");
		return -EINVAL;
	}

	printk(KERN_INFO "tw6869: bs_on_frames=%d, bs_off_frames=%d, "
			 "bs_inc_coef=%d\n", bs_on_frames, bs_off_frames,
			 bs_inc_coef);
	tw686x_bs_on_frames = bs_on_frames;
	tw686x_bs_off_frames = bs_off_frames;
	tw686x_bs_inc_coef = bs_inc_coef;

	return count;
}


static const struct file_operations proc_bs_fops = {
        .open = proc_open_bs,
        .read = seq_read,
        .write = proc_write_bs,
        .release = single_release
};



static int proc_show_debug(struct seq_file *m, void *v)
{
        struct tw686x_chip *chip = PDE_DATA(file_inode(m->file));

        struct timeval time;

        do_gettimeofday(&time);
        seq_printf(m, "tw6869[%d]: time=%ld:%d, vid_status=%X,%X,%X,%X,%X,%X,%X,%X "
                            "chip_status2=%X,%X,%X,%X,%X,%X,%X,%X "
                            "vid_standard=%X,%X,%X,%X,%X,%X,%X,%X "
                            "misc_ctrl2=%X,%X\n",
                            (chip->nr),
                            time.tv_sec, (int)(time.tv_usec/1000),
                            tw_read(TW6864_R_VSTATUS_0),
                            tw_read(TW6864_R_VSTATUS_1),
                            tw_read(TW6864_R_VSTATUS_2),
                            tw_read(TW6864_R_VSTATUS_3),
                            tw_read(TW6864_R_VSTATUS_0 + 0x400),
                            tw_read(TW6864_R_VSTATUS_1 + 0x400),
                            tw_read(TW6864_R_VSTATUS_2 + 0x400),
                            tw_read(TW6864_R_VSTATUS_3 + 0x400),
                            tw_read(TW6864_R_CHIPSTATUSII_0),
                            tw_read(TW6864_R_CHIPSTATUSII_1),
                            tw_read(TW6864_R_CHIPSTATUSII_2),
                            tw_read(TW6864_R_CHIPSTATUSII_3),
                            tw_read(TW6864_R_CHIPSTATUSII_0 + 0x400),
                            tw_read(TW6864_R_CHIPSTATUSII_1 + 0x400),
                            tw_read(TW6864_R_CHIPSTATUSII_2 + 0x400),
                            tw_read(TW6864_R_CHIPSTATUSII_3 + 0x400),
                            tw_read(TW6864_R_STANDARD_0),
                            tw_read(TW6864_R_STANDARD_1),
                            tw_read(TW6864_R_STANDARD_2),
                            tw_read(TW6864_R_STANDARD_3),
                            tw_read(TW6864_R_STANDARD_0 + 0x400),
                            tw_read(TW6864_R_STANDARD_1 + 0x400),
                            tw_read(TW6864_R_STANDARD_2 + 0x400),
                            tw_read(TW6864_R_STANDARD_3 + 0x400),
                            tw_read(TW6864_R_MISC_CTRLII2),
                            tw_read(TW6864_R_MISC_CTRLII2 + 0x400));

        return 0;
}


static int proc_open_debug(struct inode *inode_ptr, struct file *file)
{
        return single_open(file, proc_show_debug, NULL);
}

 
static const struct file_operations proc_debug_fops = {
        .open = proc_open_debug,
        .read = seq_read,
        .release = single_release
};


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
	spin_lock_init(&chip->bs_slock);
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

	if (tw686x_bs_on_frames && tw686x_bs_off_frames) {
		chip->bs_sleep_sec = 0;
		init_timer(&chip->bs_timer);
		chip->bs_timer.expires = jiffies + HZ;
		chip->bs_timer.data = (unsigned long) chip;
		chip->bs_timer.function = tw686x_bs_handle;
		add_timer(&chip->bs_timer);
	}

	return 0;
}

static void tw686x_unregister(struct tw686x_chip *chip)
{
	int i=0;

	release_mem_region(pci_resource_start(chip->pci, 0),
			   pci_resource_len(chip->pci, 0));

	if (tw686x_bs_on_frames && tw686x_bs_off_frames) {
		del_timer_sync(&chip->bs_timer);
	}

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
	unsigned long flags;
	int handled = 0;
	int i;
	u32 dma_status, pb_status, dma_error, dma_cmd, tmp;

	spin_lock_irqsave(&chip->slock, flags);
//	spin_lock(&chip->slock);
	dma_status = tw_read(TW6864_R_DMA_INT_STATUS);
	pb_status = tw_read(TW6864_R_DMA_PB_STATUS);
	dma_error = tw_read(TW6864_R_DMA_INT_ERROR);
	dma_cmd = tw_read(TW6864_R_DMA_CMD);
//	spin_unlock(&chip->slock);

	if ((dma_cmd & TW6864_R_DMA_CMD_RESETALL) && (dma_status || dma_error)) {
//	        spin_lock(&chip->slock);
		for (i=0; i<chip->vid_count; i++) {
			vdev = chip->vid_dev[i];
			if (dma_status & TW6864_R_DMA_INT_STATUS_DMA(i)) {
				tw686x_video_irq(vdev, dma_status, pb_status);
			}
			if (dma_error & TW6864_R_DMA_VINT_PTR(i)) {
				vdev->dma_err_count++;
				if (vdev->dma_reset && vdev->dma_started) {
					do_gettimeofday(&vdev->last_reset_time);
					tmp = dma_cmd & ~(1<<i);
					spin_lock(&vdev->chip->devrun_slock);
					tw_write(TW6864_R_DMA_CMD, tmp);
					tw_write(TW6864_R_DMA_CMD, dma_cmd);
					spin_unlock(&vdev->chip->devrun_slock);
				}
			}
		}
		for (i=0; i<chip->aud_count; i++) {
			adev = chip->aud_dev;
			if (dma_status & TW6864_R_DMA_INT_STATUS_DMA(i +
                                         TW686X_AUDIO_BEGIN))
				tw686x_alsa_irq(adev, dma_status, pb_status, i);
		}

		if (dma_status & TW6864_R_DMA_INT_STATUS_TOUT) {
			// test
			spin_lock(&vdev->chip->devrun_slock);
			tw_write(TW6864_R_DMA_CMD, 0);
			tw_write(TW6864_R_DMA_CMD, dma_cmd);
			spin_unlock(&vdev->chip->devrun_slock);
			printk(KERN_ERR "irq timeout, chip %d, dma_status %X, "
					 "dma_error %X, dma_cmd %X", chip->nr,
					 dma_status, dma_error, dma_cmd);
		}

		handled = 1;
//		spin_unlock(&chip->slock);
	}
//        spin_unlock(&chip->slock);
	spin_unlock_irqrestore(&chip->slock, flags);

	return IRQ_RETVAL(handled);
}


int tw6869_chip_recover(struct tw686x_chip *chip)
{
        int i, err;
        unsigned long chip_flags, int_flags;
        u32 tmp;
        struct tw686x_vdev *vdev;
	struct tw686x_adev *adev;
	struct tw686x_fh *fh;

        printk(KERN_ERR "tw6869[%d]: recovering chip\n", chip->nr);
	spin_lock_irqsave(&chip->slock, chip_flags);
        tw686x_reset(chip);
        free_irq(chip->pci->irq, chip);
        if (tw686x_enable_msi)
                pci_disable_msi(chip->pci);

	int_flags = 0;
        if (tw686x_enable_msi) {
                err = pci_enable_msi(chip->pci);
                if (err)
                        printk(KERN_ERR "tw6869[%d]: failed  to "
                                        "restore msi\n", chip->nr);
                tmp = tw_read(TW6864_R_DMA_CONFIG);
//                tmp &= 0xFFFFFF00;
                tmp |= 0x2;
                tw_write(TW6864_R_DMA_CONFIG, tmp);
	} else {
		int_flags |= IRQF_SHARED;
	}

        err = request_irq(chip->pci->irq, tw686x_irq,
                          int_flags, chip->name, chip);
        if (err < 0) {
                printk(KERN_ERR "%s: can't get IRQ %d\n",
                       chip->name, chip->pci->irq);
        }


	spin_lock(&chip->bs_slock);
        for (i=0; i<chip->vid_count; i++) {
                vdev = chip->vid_dev[i];
		fh = vdev->fh;
		if (vdev->dma_started || vdev->bs_state) {
	                spin_lock(&vdev->chip->devrun_slock);
			tw686x_dev_set_dma(vdev, fh->width, fh->height,
					   (fh->width*fh->fmt->depth) >> 3);
			tw686x_dev_set_framerate(vdev, vdev->framerate,
						 fh->vidq.field);
			tw686x_dev_set_pixelformat(vdev, fh->fmt->fourcc);
			if (!vdev->bs_state)
				tw686x_dev_run(vdev, true);
			spin_unlock(&vdev->chip->devrun_slock);
		}
/*
		if (vdev->bs_state) {
			spin_lock_irqsave(&fh->slock, fh_flags);
			tw686x_start_video_dma(vdev);
			spin_unlock_irqrestore(&fh->slock, fh_flags);
		}
*/
	}
//        chip->bs_sleep_sec = 20;
//	mod_timer(&chip->bs_timer, jiffies + chip->bs_sleep_sec * HZ);
//        printk(KERN_ERR "tw6869[%d]: unlocking bs_slock\n", chip->nr);
	spin_unlock(&chip->bs_slock);
	adev = chip->aud_dev;
	tw686x_dev_set_audio(adev->chip, adev->rate, adev->bits, 1,
			     adev->blksize);
	for (i=0; i<chip->aud_count; i++) {
		if (adev->dma_started & (1<<i)) {
			spin_lock(&adev->chip->devrun_slock);
			tw686x_dev_run_audio(adev, true, i);
			spin_unlock(&adev->chip->devrun_slock);
		}
//		spin_lock(&adev->chip->devrun_slock);
		tw6869_set_audio_gain(adev, i, adev->audio_lvl[i]);
//		spin_unlock(&adev->chip->devrun_slock);
	}
	spin_unlock_irqrestore(&chip->slock, chip_flags);
	printk(KERN_ERR "tw6869[%d]: end recovering chip\n", chip->nr);

	return 0;
}


static int tw686x_initchip(struct pci_dev *pci_dev,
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
/*
	if (dma_set_mask(&pci_dev->dev, DMA_BIT_MASK(32))) {
		printk(KERN_ERR "tw6869: No suitable DMA available");
		err = -EINVAL;
                goto fail_unreg;
	}
*/

	/* print pci info */
	pci_read_config_byte(pci_dev, PCI_CLASS_REVISION, &pci_rev);
	pci_read_config_byte(pci_dev, PCI_LATENCY_TIMER,  &pci_lat);
	printk(KERN_INFO "%s: found at %s, bus: %d, rev: %d, irq: %d, "
	       "latency: %d, mmio: 0x%llx\n", chip->name,
	       pci_name(pci_dev), pci_dev->bus->number, pci_rev, pci_dev->irq, pci_lat,
	       (unsigned long long)pci_resource_start(pci_dev, 0));

        /* AER (Advanced Error Reporting) hooks */
        pci_enable_pcie_error_reporting(pci_dev);

	pci_set_master(pci_dev);
	// payload size
//	err = pcie_set_mps(pci_dev, 128);

	if (!dma_supported(pci_dev == NULL ? NULL : &pci_dev->dev, 0xffffffff)) {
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
	tw6869_procfile_dmareg = proc_create_data("dma_reg", 0666, tw6869_procfile_dir, &proc_dmareg_fops, chip);
	if (tw6869_procfile_dmareg == NULL) {
		remove_proc_entry("dma_reg", NULL);
		printk(KERN_ALERT "Error: Could not initialize /proc/%s/%s\n",
		       tw6869_procname, "dma_reg");
		return -ENOMEM;
	}

	// procfile vb
        tw6869_procfile_vb = proc_create_data("vb", 0666, tw6869_procfile_dir, &proc_vb_fops, chip);
        if (tw6869_procfile_vb == NULL) {
                remove_proc_entry("vb", NULL);
                printk(KERN_ALERT "Error: Could not initialize /proc/%s/%s\n",
                       tw6869_procname, "vb");
                return -ENOMEM;
        }

	// procfile audio
	tw6869_procfile_audio = proc_create_data("audio", 0666, tw6869_procfile_dir, &proc_audio_fops, chip);
	if (tw6869_procfile_audio == NULL) {
		remove_proc_entry("audio", NULL);
		printk(KERN_ALERT "Error: Could not initialize /proc/%s/%s\n",
		       tw6869_procname, "audio");
                return -ENOMEM;
        }
//        tw6869_procfile_audio->read_proc = tw6869_procfile_audio_read;
//        tw6869_procfile_audio->data = chip;


	//procfile std
        tw6869_procfile_std = proc_create_data("std", 0666, tw6869_procfile_dir, &proc_std_fops, chip);
        if (tw6869_procfile_std == NULL) {
                remove_proc_entry("std", NULL);
                printk(KERN_ALERT "Error: Could not initialize /proc/%s/%s\n",
                       tw6869_procname, "std");
                return -ENOMEM;
        }

	// procfile dma reset
        tw6869_procfile_dmares = proc_create_data("dma_res", 0666, tw6869_procfile_dir, &proc_dmares_fops, chip);
        if (tw6869_procfile_dmares == NULL) {
                remove_proc_entry("dma_res", NULL);
                printk(KERN_ALERT "Error: Could not initialize /proc/%s/%s\n",
                       tw6869_procname, "dma_res");
                return -ENOMEM;
        }

	// procfile bs reset
	tw6869_procfile_bs = proc_create_data("bs", 0666, tw6869_procfile_dir, &proc_bs_fops, chip);
	if (tw6869_procfile_bs == NULL) {
		remove_proc_entry("bs", NULL);
		printk(KERN_ALERT "Error: Could not initialize /proc/%s/%s\n",
		       tw6869_procname, "bs");
		return -ENOMEM;
	}


        // procfile debug
	tw6869_procfile_debug = proc_create_data("debug", 0666, tw6869_procfile_dir, &proc_debug_fops, chip);
	if (tw6869_procfile_debug == NULL) {
		remove_proc_entry("debug", NULL);
		printk(KERN_ALERT "Error: Could not initialize /proc/%s/%s\n",
		       tw6869_procname, "debug");
		return -ENOMEM;
	}
//	tw6869_procfile_debug->read_proc = tw6869_procfile_debug_read;
//	tw6869_procfile_debug->data = chip;


#if(LINUX_VERSION_CODE <= KERNEL_VERSION(2,6,30))
	pci_set_drvdata(pci_dev, chip);
#endif
        pci_save_state(pci_dev);
        chip->pci_saved_state = pci_store_saved_state(pci_dev);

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

static void tw686x_finichip(struct pci_dev *pci_dev)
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
	remove_proc_entry("audio", tw6869_procfile_dir);
	remove_proc_entry("std", tw6869_procfile_dir);
	remove_proc_entry("dma_res", tw6869_procfile_dir);
	remove_proc_entry("bs", tw6869_procfile_dir);
	remove_proc_entry("debug", tw6869_procfile_dir);
	remove_proc_entry(tw6869_procname_dir, NULL);

	tw686x_shutdown(chip);

        /* AER disable */
        pci_disable_pcie_error_reporting(pci_dev);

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
	kfree(chip->pci_saved_state);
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
//        if (state == pci_channel_io_frozen)
	return PCI_ERS_RESULT_NEED_RESET;
//        return PCI_ERS_RESULT_CAN_RECOVER;
}

static pci_ers_result_t tw6869_link_reset(struct pci_dev *dev)
{
        printk(KERN_ERR "tw6869: link reset\n");
        return 0;
}

static pci_ers_result_t tw6869_slot_reset(struct pci_dev *dev)
{
        printk(KERN_ERR "tw6869: slot reset\n");
        return 0;
}

/*
static pci_ers_result_t tw6869_reset_link(struct pci_dev *dev)
{
	printk(KERN_ERR "tw6869: reset link\n");
	return PCI_ERS_RESULT_RECOVERED;
}
*/

static void tw6869_resume(struct pci_dev *dev)
{
        printk(KERN_ERR  "tw6869: resume\n");
}


/* PCI Error Recovery (ERS) */
static struct pci_error_handlers tw6869_err_handler = {
        .error_detected = tw6869_error_detected,
        .link_reset = tw6869_link_reset,
        .slot_reset = tw6869_slot_reset,
//	.reset_link = tw6869_reset_link;
        .resume = tw6869_resume,
};


static struct pci_driver tw686x_pci_driver = {
        .name     = "tw6869",
        .id_table = tw686x_pci_tbl,
        .probe    = tw686x_initchip,
        .remove   = tw686x_finichip,
        .err_handler = &tw6869_err_handler,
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
//	printk(KERN_INFO "tw6869 driver dma_mode=%x, debug=%x, audio_rate=%d\n",
//               tw686x_dmamode, tw686x_debug, tw686x_audio_rate);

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
