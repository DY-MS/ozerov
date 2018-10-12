/*
 * Driver for Intersil|Techwell TW6869 based DVR cards
 *
 * (c) 2011-12 liran <jli11@intersil.com> [Intersil|Techwell China]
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
 *
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#include <linux/module.h>
#include <linux/list.h>
#include <linux/pagemap.h>
#include <linux/kthread.h>
#include <linux/freezer.h>


#include <media/v4l2-common.h>
#include <media/v4l2-ioctl.h>

#include "tw686x.h"
#include "tw686x-device.h"
#include "tw686x-reg.h"


MODULE_DESCRIPTION("v4l2 driver module for tw686x based DVR cards");
MODULE_AUTHOR("Leonid Moiseev <Leonid.Moiseev@tns-global.ru>, liran <jli11@intersil.com>");
MODULE_LICENSE("GPL");

static int tw686x_vidcount = 0;

struct videobuf_dma_contig_memory {
	u32 magic;
	void *vaddr;
	dma_addr_t dma_handle;
	unsigned long size;
};

/* ------------------------------------------------------------------- */
/* static data                                                         */

#define FORMAT_FLAGS_PACKED       0x01

static struct tw686x_fmt formats[] = {
	{
		.name     = "4:2:2, packed, YUYV",
		.fourcc   = V4L2_PIX_FMT_YUYV,
		.depth    = 16,
		.flags    = FORMAT_FLAGS_PACKED,
	}, {
		.name     = "4:2:2, packed, UYVY",
		.fourcc   = V4L2_PIX_FMT_UYVY,
		.depth    = 16,
		.flags    = FORMAT_FLAGS_PACKED,
	}, {
		.name     = "15 bpp RGB, le",
		.fourcc   = V4L2_PIX_FMT_RGB555,
		.depth    = 16,
		.flags    = FORMAT_FLAGS_PACKED,
	}, {
		.name     = "16 bpp RGB, le",
		.fourcc   = V4L2_PIX_FMT_RGB565,
		.depth    = 16,
		.flags    = FORMAT_FLAGS_PACKED,
	}, {
		.name     = "4:1:1, packed, Y41P",
		.fourcc   = V4L2_PIX_FMT_Y41P,
		.depth    = 12,
		.flags    = FORMAT_FLAGS_PACKED,
	},
};

static const struct v4l2_queryctrl no_ctrl = {
	.name  = "42",
	.flags = V4L2_CTRL_FLAG_DISABLED,
};

static const struct v4l2_queryctrl video_ctrls[] = {
	/* --- video --- */
	{
		.id            = V4L2_CID_BRIGHTNESS,
		.name          = "Brightness",
		.minimum	   = -128,
		.maximum	   = 127,
		.step		   = 1,
		.default_value = 20,
		.type          = V4L2_CTRL_TYPE_INTEGER,
	},{
		.id            = V4L2_CID_CONTRAST,
		.name          = "Contrast",
		.minimum       = 0,
		.maximum       = 255,
		.step          = 1,
		.default_value = 100,
		.type          = V4L2_CTRL_TYPE_INTEGER,
	},{
		.id            = V4L2_CID_SATURATION,
		.name          = "Saturation",
		.minimum       = 0,
		.maximum       = 255,
		.step          = 1,
		.default_value = 128,
		.type          = V4L2_CTRL_TYPE_INTEGER,
	},{
		.id            = V4L2_CID_HUE,
		.name          = "Hue",
		.minimum       = -128,
		.maximum       = 127,
		.step          = 1,
		.default_value = 0,
		.type          = V4L2_CTRL_TYPE_INTEGER,
	},
};
static const unsigned int CTRLS = ARRAY_SIZE(video_ctrls);

static const struct v4l2_queryctrl* ctrl_by_id(unsigned int id)
{
	unsigned int i;

	for (i = 0; i < CTRLS; i++)
		if (video_ctrls[i].id == id)
			return video_ctrls+i;
	return NULL;
}

static struct tw686x_fmt *format_by_fourcc(unsigned int fourcc)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(formats); i++)
		if (formats[i].fourcc == fourcc)
			return formats+i;

//	printk(KERN_ERR "%s(0x%08x) NOT FOUND\n", __func__, fourcc);
	return NULL;
}


void tw686x_start_video_dma(struct tw686x_vdev *dev)
{
	struct tw686x_fh *fh = dev->fh;

	fh->active_vb = (void *)dev->fakevb_dma;
	fh->next_vb = (void *)dev->fakevb_dma;
	spin_lock(&dev->chip->devrun_slock);
        printk(KERN_INFO "tw6869[%d]: video%d: DMA on\n",
                         dev->chip->nr,
                         dev->chip->nr*8 + dev->channel_id);
	tw686x_dev_set_dmabuf(dev, 0, &dev->fakevb_dma, true);
	tw686x_dev_set_dmabuf(dev, 1, &dev->fakevb_dma, true);
	if (dev->buf_needs == 4) {
		tw686x_dev_set_dmabuf(dev, 2, &dev->fakevb_dma, true);
		tw686x_dev_set_dmabuf(dev, 3, &dev->fakevb_dma, true);
	}
	dev->bs_state = false;
	dev->bs_frames_count = 0;
	dev->dma_started = true;
	tw686x_dev_run(dev, true);
	spin_unlock(&dev->chip->devrun_slock);

	return;
}


void tw686x_stop_video_dma(struct tw686x_vdev *dev)
{
        struct tw686x_fh *fh = dev->fh;

        spin_lock(&dev->chip->devrun_slock);
        printk(KERN_INFO "tw6869[%d]: video%d: BS mode on\n",
                         dev->chip->nr,
                         dev->chip->nr*8 + dev->channel_id);
        dev->bs_state = true;
        dev->bs_frames_count = 0;
        dev->dma_started = false;
        tw686x_dev_run(dev, false);
        spin_unlock(&dev->chip->devrun_slock);

        if (fh->active_vb != (void *)dev->fakevb_dma)
                list_add_tail(&fh->active_vb->queue, &fh->vidq_queued);

        if (fh->next_vb != (void *)dev->fakevb_dma)
                list_add_tail(&fh->next_vb->queue, &fh->vidq_queued);

        fh->active_vb = NULL;
        fh->next_vb = NULL;

        return;
}


static void tw6869_activate_vb(struct tw686x_vdev *dev, int pb)
{
	struct tw686x_fh *fh = dev->fh;
	struct videobuf_buffer *vb;
	unsigned long flags = 0;

	if (!dev->dma_started) {
		printk(KERN_ERR "dma is not started: chip %d, dev %d",
				dev->chip->nr, dev->channel_id);
		return;
	}
	spin_lock_irqsave(&fh->slock, flags);
	// blue screen on
	if (fh->active_vb == NULL && fh->next_vb == NULL) {
		spin_unlock_irqrestore(&fh->slock, flags);
		return;
	}
        if (fh->active_vb != (void *)dev->fakevb_dma)
                list_add_tail(&fh->active_vb->queue, &fh->vidq_active);
	fh->active_vb = fh->next_vb;
	if (list_empty(&fh->vidq_queued)) {
//		printk(KERN_ERR "tw6869 inc queue is empty, chip %d, "
//				"channel %d", dev->chip->nr, dev->channel_id);
		fh->next_vb = (void *)dev->fakevb_dma;
		tw686x_dev_set_dmabuf(dev, pb, &dev->fakevb_dma, true);
		dev->vb_lost++;
		spin_unlock_irqrestore(&fh->slock, flags);
		return;
	}
	vb = list_first_entry(&fh->vidq_queued, struct videobuf_buffer, queue);
        list_del(&vb->queue);
	vb->state = VIDEOBUF_ACTIVE;
	fh->next_vb = vb;
	tw686x_dev_set_dmabuf(dev, pb, vb, false);
	spin_unlock_irqrestore(&fh->slock, flags);
	return;
}


extern void tw686x_bs_handle(unsigned long data)
{
	struct tw686x_chip *chip = (struct tw686x_chip *) data;
	struct tw686x_vdev *dev;
	struct tw686x_fh *fh;
	struct videobuf_buffer *vb;
	u32 tmp;
	int i, j;
	unsigned long flags = 0;
	u32 *color;
	bool good_signal;


	spin_lock(&chip->bs_slock);
	if (chip->bs_sleep_sec) {
		for (i=0; i<chip->vid_count; i++) {
			dev = chip->vid_dev[i];
			fh = dev->fh;
			if (dev->bs_state) {
				spin_lock_irqsave(&fh->slock, flags);
				tw686x_start_video_dma(dev);
				spin_unlock_irqrestore(&fh->slock, flags);
			}
		}
		mod_timer(&chip->bs_timer, jiffies + chip->bs_sleep_sec * HZ);
		chip->bs_sleep_sec = 0;
		spin_unlock(&chip->bs_slock);
		return;
	}
	spin_unlock(&chip->bs_slock);

	for (i=0; i<chip->vid_count; i++) {
		dev = chip->vid_dev[i];
		if (!dev->dma_started && !dev->bs_state)
			continue;

		fh = dev->fh;

		tmp = tw686x_dev_get_decoderstatus(dev);

		// 0x80 = VDLOSS, 0x40 = HLOCH, 0x8 = VLOCK
		good_signal = (tmp & 0x80) || ((tmp & 0x40) && (tmp & 0x8));
		if (dev->bs_state) {
			if (good_signal) {
				dev->bs_frames_count++;
				if (dev->bs_frames_count == tw686x_bs_off_frames) {
					spin_lock_irqsave(&fh->slock, flags);
					tw686x_start_video_dma(dev);
					spin_unlock_irqrestore(&fh->slock, flags);
				}
			} else {
				if (dev->bs_frames_count >= tw686x_bs_inc_coef)
					dev->bs_frames_count -= tw686x_bs_inc_coef;
				else
					dev->bs_frames_count = 0;
			}
		} else {
			if (!good_signal) {
				dev->bs_frames_count += tw686x_bs_inc_coef;
				if (dev->bs_frames_count >= tw686x_bs_on_frames) {
					spin_lock_irqsave(&fh->slock, flags);
					tw686x_stop_video_dma(dev);
					spin_unlock_irqrestore(&fh->slock, flags);
				}
			} else {
				if (dev->bs_frames_count)
					dev->bs_frames_count--;
			}
		}

		if (!dev->bs_state)
			continue;

		spin_lock_irqsave(&fh->slock, flags);
		while (!list_empty(&fh->vidq_queued)) {
			vb = list_first_entry(&fh->vidq_queued,
					      struct videobuf_buffer, queue);
			list_del(&vb->queue);
			vb->state = VIDEOBUF_ACTIVE;
			color = ((struct videobuf_dma_contig_memory *) vb->priv)->vaddr;
			for (j=vb->size/sizeof(u32)-1; j>=0; j--)
				color[j] = BS_COLOR;
			list_add_tail(&vb->queue, &fh->vidq_active);
		}
		spin_unlock_irqrestore(&fh->slock, flags);
	}

	if (chip->ring_thread)
		wake_up_interruptible_all(&chip->ring_thread_wait);

	mod_timer(&chip->bs_timer, jiffies+HZ/25);

}


static void tw6869_handle_ring(struct tw686x_chip *chip)
{
	struct tw686x_vdev *dev;
	struct tw686x_fh *fh;
	struct videobuf_buffer *vb;
	unsigned long flags = 0;
	int i;

	// after aer recovery
	if (tw_read(TW6864_R_DMA_CONFIG) == 0)
		tw6869_chip_recover(chip);

	for (i=0; i<chip->vid_count; i++) {
		dev = chip->vid_dev[i];
		fh = dev->fh;
		if (!dev->dma_started && !dev->bs_state)
			continue;
		spin_lock_irqsave(&fh->slock, flags);
		if (list_empty(&fh->vidq_active)) {
			spin_unlock_irqrestore(&fh->slock, flags);
			continue;
		}
		vb = list_first_entry(&fh->vidq_active,
                                      struct videobuf_buffer, queue);
		list_del(&vb->queue);
                dev->vb_count--;
                spin_unlock_irqrestore(&fh->slock, flags);
                vb->state = VIDEOBUF_DONE;
		do_gettimeofday(&vb->ts);
		wake_up(&vb->done);
		do_gettimeofday(&dev->lastvb_ts);
	}

	return;
}

static int tw6869_ring_thread(void *data)
{
        struct tw686x_chip *chip = data;
        DECLARE_WAITQUEUE(wait, current);

        set_freezable();
        add_wait_queue(&chip->ring_thread_wait, &wait);

        for (;;) {
                long timeout = schedule_timeout_interruptible(HZ);
                if (timeout == -ERESTARTSYS || kthread_should_stop())
                        break;
                tw6869_handle_ring(chip);
                try_to_freeze();
        }

        remove_wait_queue(&chip->ring_thread_wait, &wait);

        return 0;
}



static int tw6869_ring_start(struct tw686x_chip *chip)
{
	int err = 0;

	if (atomic_inc_return(&chip->video_users) > 1)
		return 0;

	chip->ring_thread = kthread_run(tw6869_ring_thread, chip, "ring_video");
	if (IS_ERR(chip->ring_thread)) {
		err = PTR_ERR(chip->ring_thread);
		chip->ring_thread = NULL;
	}
	return err;
}


static void tw6869_ring_stop(struct tw686x_chip *chip)
{
	if (atomic_dec_return(&chip->video_users) > 0)
		return;

	if (chip->ring_thread) {
		kthread_stop(chip->ring_thread);
		chip->ring_thread = NULL;
	}
}


/* ----------------------------------------------------------------------- */
/* resource management                                                     */

static int res_get(struct tw686x_vdev *dev, struct tw686x_fh *fh, 
		   unsigned int bit)
{
	if (fh->resources & bit)
		/* have it already allocated */
		return 1;

	/* is it free? */
	mutex_lock(&dev->lock);
	if (dev->resources & bit) {
		/* no, someone else uses it */
		mutex_unlock(&dev->lock);
		return 0;
	}
	/* it's free, grab it */
	fh->resources |= bit;
	dev->resources |= bit;
	dvprintk(DPRT_LEVEL0, dev, "res: get %d\n",bit);
	mutex_unlock(&dev->lock);

	return 1;
}

static int res_check(struct tw686x_fh *fh, unsigned int bit)
{
	return (fh->resources & bit);
}

static int res_locked(struct tw686x_vdev *dev, unsigned int bit)
{
	return (dev->resources & bit);
}

static
void res_free(struct tw686x_vdev *dev, struct tw686x_fh *fh, unsigned int bits)
{
	BUG_ON((fh->resources & bits) != bits);

	mutex_lock(&dev->lock);
	fh->resources  &= ~bits;
	dev->resources &= ~bits;
	dvprintk(DPRT_LEVEL0, dev, "res: put %d\n",bits);
	mutex_unlock(&dev->lock);
}

static int tw686x_set_tvnorm(struct tw686x_vdev *dev, v4l2_std_id norm)
{
	dvprintk(DPRT_LEVEL0, dev, "%s(norm = 0x%08x) name: [%s]\n",
		 __func__,
		 (unsigned int)norm,
		 v4l2_norm_to_name(norm));

	mutex_lock(&dev->lock);
	dev->tvnorm = norm;
	tw686x_dev_set_standard(dev, norm, true);


#if(LINUX_VERSION_CODE >= KERNEL_VERSION(4,9,0))
        call_all(dev->chip, video, s_std, norm);
#elif(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
	call_all(dev->chip, core, s_std, norm);
#endif
	mutex_unlock(&dev->lock);

	return 0;
}


static void buffer_release(struct videobuf_queue *vq,
	struct videobuf_buffer *vb)
{
	struct videobuf_dmabuf *dma;
	struct tw686x_fh *fh  = vq->priv_data;
	struct tw686x_vdev *dev = fh->dev;

//	printk(KERN_ERR "in buffer release, chip %d, channel %d",
//			dev->chip->nr, dev->channel_id);
	dvprintk(DPRT_LEVEL0, dev, "%s(%d) state=%d\n", __func__, vb->i, vb->state);

	BUG_ON(in_interrupt());

#if(LINUX_VERSION_CODE >= KERNEL_VERSION(2,6,32))
	videobuf_waiton(vq, vb, 0, 0);
#else
	videobuf_waiton(vb, 0, 0);
#endif

    if( IS_TW686X_DMA_MODE_BLOCK ) {
        videobuf_dma_contig_free(vq, vb);
    }
    else {
        dma = videobuf_to_dma(vb);
#if(LINUX_VERSION_CODE >= KERNEL_VERSION(2,6,32))
        videobuf_dma_unmap(vq->dev, dma);
#else
        videobuf_dma_unmap(vq, dma);
#endif
        videobuf_dma_free(dma);
    }

	vb->state = VIDEOBUF_NEEDS_INIT;
}

static int buffer_setup(struct videobuf_queue *vq, unsigned int *count,
	unsigned int *size)
{
	struct tw686x_fh *fh = vq->priv_data;
	struct tw686x_vdev *dev = fh->dev;


	dvprintk(DPRT_LEVEL0, dev, "%s(%d)\n", __func__, *count);
//	printk(KERN_ERR "in buffer setup");

	*size = (fh->fmt->depth * fh->width * fh->height) >> 3;

	if (!*count || (*count > TW686X_BUFFER_COUNT)) {
		*count = TW686X_BUFFER_COUNT;
	}
	if (*count < TW686X_MIN_BUFFER_COUNT)
		*count = TW686X_MIN_BUFFER_COUNT;

	return 0;
}

static int buffer_prepare(struct videobuf_queue *q, struct videobuf_buffer *vb,
	       enum v4l2_field field)
{
	struct tw686x_fh *fh = q->priv_data;
	struct tw686x_vdev *dev = fh->dev;
	int rc;

	dvprintk(DPRT_LEVEL0, dev, "%s(%d)\n", __func__, vb->i);

	BUG_ON(fh->fmt == NULL);

	if (fh->width < TW686X_MIN_WIDTH || 
	    fh->width > norm_maxw(dev->tvnorm) ||
	    fh->height < TW686X_MIN_HEIGHT ||
	    fh->height > norm_maxh(dev->tvnorm))
		return -EINVAL;

	vb->size = (fh->width * fh->height * fh->fmt->depth) >> 3;
/*
	if (vb->size <= TW686X_SG_PBLEN) {
		buf->sg_ofo = 1;
		buf->sg_bytes_pb = buf->vb.size;
	} else {
		buf->sg_ofo = 0;
		buf->sg_bytes_pb = buf->vb.size / (
		    (buf->vb.size <= TW686X_SG_PBLEN*2) ? 2 : 4);
	}
*/
	if (vb->baddr != 0  &&  vb->bsize < vb->size)
		return -EINVAL;

	if (vb->width != fh->width ||
	    vb->height != fh->height ||
	    vb->field != field) {
		vb->width = fh->width;
		vb->height = fh->height;
		vb->field = field;
		vb->state = VIDEOBUF_NEEDS_INIT;
	}

	if (vb->state == VIDEOBUF_NEEDS_INIT) {
		rc = videobuf_iolock(q, vb, NULL);
		if (rc != 0)
			goto fail;
	}

	vb->state = VIDEOBUF_PREPARED;

	return 0;

 fail:
	buffer_release(q, vb);
	return rc;
}


static void buffer_queue(struct videobuf_queue *vq, struct videobuf_buffer *vb)
{
        struct tw686x_fh *fh = vq->priv_data;
        struct tw686x_vdev *dev = fh->dev;
	unsigned long flags = 0;

	spin_lock_irqsave(&fh->slock, flags);
	vb->state = VIDEOBUF_QUEUED;
	if (!dev->dma_started && !dev->bs_state) {
		tw686x_start_video_dma(dev);
	}
	list_add_tail(&vb->queue, &fh->vidq_queued);
	dev->vb_count++;
	spin_unlock_irqrestore(&fh->slock, flags);
}

static struct videobuf_queue_ops tw686x_video_qops = {
	.buf_setup    = buffer_setup,
	.buf_prepare  = buffer_prepare,
	.buf_queue    = buffer_queue,
	.buf_release  = buffer_release,
};

static int video_open(struct file *file)
{
	struct tw686x_chip *chip;
	struct tw686x_vdev *h = video_drvdata(file);
	struct tw686x_vdev *dev = NULL;
	struct tw686x_fh *fh;
	struct list_head *list;
	enum v4l2_buf_type type = 0;
	int i = 0;
	int err;

	mutex_lock(&tw686x_chiplist_lock);
	list_for_each(list, &tw686x_chiplist) {
		chip = list_entry(list, struct tw686x_chip, chiplist);
		for (i=0; i<chip->vid_count; i++)
			if (chip->vid_dev[i] == h) {
				dev = h;
				type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
				break;
			}
	}
	mutex_unlock(&tw686x_chiplist_lock);
	if (dev == NULL)
		return -ENODEV;
	chip = dev->chip;

	dvprintk(DPRT_LEVEL0, dev, "%s() minor=%d type=%s\n", __func__,
		 dev->video_dev->minor, v4l2_type_names[type]);
//        printk(KERN_ERR "in video open, chip %d, channel %d",
//                        chip->nr, dev->channel_id);

	if (dev->fh != NULL)
		return -ENODEV;


	// allocate + initialize per filehandle data
	fh = kzalloc(sizeof(*fh), GFP_KERNEL);
	if (fh == NULL)
		return -ENOMEM;
        spin_lock_init(&fh->slock);
        INIT_LIST_HEAD(&fh->vidq_active);
        INIT_LIST_HEAD(&fh->vidq_queued);
	fh->dev = dev;
	file->private_data = fh;

	do_gettimeofday(&dev->last_reset_time);

	dev->fh = fh;
	dev->dma_started = false;
	dev->dma_reset = tw686x_reset_dma;
	dev->dma_err_count = 0;
	dev->vb_count = 0;
	dev->vb_lost = 0;
	dev->buf_needs = 2;
        dev->bs_state = false;
        dev->bs_frames_count = 0;

        mutex_lock(&chip->ring_lock);
        err = tw6869_ring_start(chip);
        if (err) {
                printk(KERN_ERR "failed to start ring thread");
                kfree(fh);
                return err;
        }
	mutex_unlock(&chip->ring_lock);

	// 1/25 second
	fh->active_vb = NULL;
	fh->next_vb = NULL;
	fh->type = type;
	fh->width = dev->width;
	fh->height = dev->height;
	fh->fmt = dev->fmt;
	fh->bytesperline = fh->width*2;
	fh->ctl_bright = dev->ctl_bright;
	fh->ctl_contrast = dev->ctl_contrast;
	fh->ctl_hue = dev->ctl_hue;
	fh->ctl_saturation = dev->ctl_saturation;
	//v4l2_prio_open(&dev->prio,&fh->prio);

#if(LINUX_VERSION_CODE >= KERNEL_VERSION(2,6,32))
	if (IS_TW686X_DMA_MODE_BLOCK)
		videobuf_queue_dma_contig_init(&fh->vidq, 
		    &tw686x_video_qops, &chip->pci->dev,
		    dev->slock,
		    V4L2_BUF_TYPE_VIDEO_CAPTURE,
		    V4L2_FIELD_INTERLACED,
		    sizeof(struct videobuf_buffer),
		    fh, NULL);
	else
		videobuf_queue_sg_init(&fh->vidq, &tw686x_video_qops,
		    &chip->pci->dev, dev->slock,
		    V4L2_BUF_TYPE_VIDEO_CAPTURE,
		    V4L2_FIELD_INTERLACED,
                    sizeof(struct videobuf_buffer),
		    fh, NULL);
#else
	if (IS_TW686X_DMA_MODE_BLOCK)
		videobuf_queue_dma_contig_init(&fh->vidq, 
		    &tw686x_video_qops, &chip->pci->dev,
		    dev->slock,
		    V4L2_BUF_TYPE_VIDEO_CAPTURE,
		    V4L2_FIELD_INTERLACED,
                    sizeof(struct videobuf_buffer),
                    fh);
	else
		videobuf_queue_sg_init(&fh->vidq, &tw686x_video_qops,
		    &chip->pci->dev, dev->slock,
		    V4L2_BUF_TYPE_VIDEO_CAPTURE,
		    V4L2_FIELD_INTERLACED,
                    sizeof(struct videobuf_buffer),
		    fh);
#endif
	return 0;
}

static ssize_t video_read(struct file *file, char __user *data,
			  size_t count, loff_t *ppos)
{
	struct tw686x_fh *fh = file->private_data;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	if (res_locked(dev,RESOURCE_VIDEO))
		return -EBUSY;

	return videobuf_read_one(&fh->vidq, data, count, ppos,
				 file->f_flags & O_NONBLOCK);
}

static unsigned int video_poll(struct file *file,
			       struct poll_table_struct *wait)
{
	struct tw686x_fh *fh = file->private_data;
        return videobuf_poll_stream(file, &fh->vidq, wait);
}

#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
static int video_release(struct file *file)
#else
static int video_release(struct inode *inode, struct file *file)
#endif
{
	struct tw686x_fh *fh = file->private_data;
	struct tw686x_vdev *dev = fh->dev;
	struct tw686x_chip *chip = dev->chip;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);
	printk(KERN_INFO "tw6868[%d]: video%d: release\n",
			 chip->nr, chip->nr * 8 + dev->channel_id);

	/* stop video capture */
	if (res_check(fh, RESOURCE_VIDEO)) {
		res_free(dev,fh,RESOURCE_VIDEO);
	        spin_lock(&dev->chip->devrun_slock);
		tw686x_dev_run(dev, false);
		dev->bs_state = false;
		dev->dma_started = false;
		spin_unlock(&dev->chip->devrun_slock);
		videobuf_streamoff(&fh->vidq);
	}

	spin_lock(&dev->chip->devrun_slock);
	tw686x_dev_run(dev, false);
	dev->bs_state = false;
	dev->dma_started = false;
	spin_unlock(&dev->chip->devrun_slock);
	if (fh->vidq.read_buf) {
		buffer_release(&fh->vidq, fh->vidq.read_buf);
		kfree(fh->vidq.read_buf);
	}
	mutex_lock(&chip->ring_lock);
	tw6869_ring_stop(chip);
	mutex_unlock(&chip->ring_lock);

	videobuf_mmap_free(&fh->vidq);
	file->private_data = NULL;
	dev->fh = NULL;
	kfree(fh);

	return 0;
}

static int video_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct tw686x_fh *fh = file->private_data;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	return videobuf_mmap_mapper(&fh->vidq, vma);
}

/* ------------------------------------------------------------------ */
/* VIDEO IOCTLS                                                       */

static int vidioc_g_fmt_vid_cap(struct file *file, void *priv,
				struct v4l2_format *f)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	f->fmt.pix.width = fh->width;
	f->fmt.pix.height = fh->height;
	f->fmt.pix.field = dev->field;
	f->fmt.pix.pixelformat = fh->fmt->fourcc;
	f->fmt.pix.bytesperline = (f->fmt.pix.width * fh->fmt->depth) >> 3;
	f->fmt.pix.sizeimage = f->fmt.pix.height * f->fmt.pix.bytesperline;

	return 0;
}

static int vidioc_try_fmt_vid_cap(struct file *file, void *priv,
				  struct v4l2_format *f)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;
	struct tw686x_fmt *fmt;
	enum v4l2_field field;
	unsigned int maxw, maxh;

	dvprintk(DPRT_LEVEL0, dev, "%s(fourcc=0x%x, field=%d, %dx%d)\n", __func__,
            f->fmt.pix.pixelformat, f->fmt.pix.field, f->fmt.pix.width, f->fmt.pix.height);

	fmt = format_by_fourcc(f->fmt.pix.pixelformat);
	if (fmt == NULL)
		return -EINVAL;

//	field = f->fmt.pix.field;
	maxw = norm_maxw(dev->tvnorm);
	maxh = norm_maxh(dev->tvnorm);
	if (f->fmt.pix.width == -1)
		f->fmt.pix.width = fh->width;
	if (f->fmt.pix.height == -1)
		f->fmt.pix.height = fh->height;

//	if (field == V4L2_FIELD_ANY) {
	field = (f->fmt.pix.height > maxh/2)
		? V4L2_FIELD_INTERLACED
		: V4L2_FIELD_BOTTOM;
//	}

	switch (field) {
	case V4L2_FIELD_TOP:
	case V4L2_FIELD_BOTTOM:
		maxh = maxh / 2;
		break;
	case V4L2_FIELD_INTERLACED:
		break;
	default:
		return -EINVAL;
	}

	f->fmt.pix.field = field;
	f->fmt.pix.width &= ~0x0F;
	f->fmt.pix.height&= ~0x0F;

#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
	v4l_bound_align_image(&f->fmt.pix.width, TW686X_MIN_WIDTH, maxw, 2,
		      &f->fmt.pix.height, TW686X_MIN_HEIGHT, maxh, 0, 0);
#else
	if (f->fmt.pix.height < TW686X_MIN_HEIGHT)
		f->fmt.pix.height = TW686X_MIN_HEIGHT;
	if (f->fmt.pix.height > maxh)
		f->fmt.pix.height = maxh;
	if (f->fmt.pix.width < TW686X_MIN_WIDTH)
		f->fmt.pix.width = TW686X_MIN_WIDTH;
	if (f->fmt.pix.width > maxw)
		f->fmt.pix.width = maxw;
	f->fmt.pix.width &= ~0x03;
#endif
	f->fmt.pix.bytesperline = (f->fmt.pix.width * fmt->depth) >> 3;
	f->fmt.pix.sizeimage = f->fmt.pix.height * f->fmt.pix.bytesperline;

	return 0;
}

static int vidioc_s_fmt_vid_cap(struct file *file, void *priv,
				struct v4l2_format *f)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;
	int err;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);


	err = vidioc_try_fmt_vid_cap(file, priv, f);
	if (0 != err)
		return err;

	fh->fmt = format_by_fourcc(f->fmt.pix.pixelformat);
	fh->width = f->fmt.pix.width;
	fh->height = f->fmt.pix.height;
	fh->bytesperline = f->fmt.pix.bytesperline;
//	fh->vidq.field = f->fmt.pix.field;
	dev->fmt = fh->fmt;
	dev->width = fh->width;
	dev->height = fh->height;
	dev->bytesperline = fh->bytesperline;
	dev->field = f->fmt.pix.field;
	if (IS_TW686X_DMA_MODE_BLOCK)
		dev->buf_needs = (V4L2_FIELD_HAS_BOTH(dev->field) ? 2 : 4);
	else
		dev->buf_needs = 2;

	dvprintk(2, dev, "%s() width=%d height=%d field=%d\n", __func__,
		 fh->width, fh->height, fh->vidq.field);

	tw686x_dev_set_pixelformat(dev, f->fmt.pix.pixelformat);

#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
#if(LINUX_VERSION_CODE < KERNEL_VERSION(2,6,35))
	call_all(dev->chip, video, s_fmt, f);
#endif
#endif

	return 0;
}

static int vidioc_querycap(struct file *file, void  *priv,
			   struct v4l2_capability *cap)
{
	struct tw686x_vdev *dev  = ((struct tw686x_fh *)priv)->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	sprintf(cap->driver, "%s", "tw6869");
	sprintf(cap->card, "%s", "TW6869 PC-DVR");
	sprintf(cap->bus_info, "PCIe:%s", pci_name(dev->chip->pci));
	cap->version = TW686X_VERSION_CODE;
	cap->capabilities =
		V4L2_CAP_VIDEO_CAPTURE |
		V4L2_CAP_READWRITE     |
		V4L2_CAP_STREAMING;

	return 0;
}

static int vidioc_enum_fmt_vid_cap(struct file *file, void  *priv,
				   struct v4l2_fmtdesc *f)
{
	struct tw686x_fh *fh   = priv;
	struct tw686x_vdev *dev= fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s(%d)\n", __func__, f->index);

	if (unlikely(f->index >= ARRAY_SIZE(formats)))
		return -EINVAL;

	strlcpy(f->description, formats[f->index].name,
		sizeof(f->description));
	f->pixelformat = formats[f->index].fourcc;

	return 0;
}

#ifdef CONFIG_VIDEO_V4L1_COMPAT
static int vidiocgmbuf(struct file *file, void *priv,
		       struct video_mbuf *mbuf)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	return 0;
}
#endif

static int vidioc_reqbufs(struct file *file, void *priv,
			  struct v4l2_requestbuffers *p)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	return videobuf_reqbufs(&fh->vidq, p);
}

static int vidioc_querybuf(struct file *file, void *priv,
			   struct v4l2_buffer *p)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	return videobuf_querybuf(&fh->vidq, p);
}

static int vidioc_qbuf(struct file *file, void *priv,
		       struct v4l2_buffer *p)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	return videobuf_qbuf(&fh->vidq, p);
}

static int vidioc_dqbuf(struct file *file, void *priv,
			struct v4l2_buffer *p)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	return videobuf_dqbuf(&fh->vidq, p, file->f_flags & O_NONBLOCK);
}

static int vidioc_streamon(struct file *file, void *priv,
			   enum v4l2_buf_type i)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(1, dev, "%s()\n", __func__);

	if (unlikely(fh->type != V4L2_BUF_TYPE_VIDEO_CAPTURE))
		return -EINVAL;
	if (unlikely(i != fh->type))
		return -EINVAL;
	if (unlikely(!res_get(dev, fh, RESOURCE_VIDEO)))
		return -EBUSY;

	if (dev->framerate == 0)
		dev->framerate = TW686X_MAX_FRAMERATE(dev->tvnorm);

	tw686x_dev_set_dma(dev, fh->width, fh->height,
                           (fh->width*fh->fmt->depth) >> 3);
	tw686x_dev_set_framerate(dev, dev->framerate, fh->vidq.field);

	return videobuf_streamon(&fh->vidq);
}

static int vidioc_streamoff(struct file *file, void *priv, enum v4l2_buf_type i)
{
	struct tw686x_fh *fh   = priv;
	struct tw686x_vdev *dev= fh->dev;

	dvprintk(1, dev, "%s(%d)\n", __func__, fh->vidq.streaming);

	if (!res_check(fh, RESOURCE_VIDEO))
		return 0;

	res_free(dev, fh, RESOURCE_VIDEO);

	if (IS_TW686X_DMA_MODE_BLOCK && !fh->vidq.streaming)
		return 0;

	return videobuf_streamoff(&fh->vidq);
}

static int vidioc_g_std(struct file *file, void *priv, v4l2_std_id *tvnorms)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);
	*tvnorms = dev->tvnorm;

	return 0;
}


#if(LINUX_VERSION_CODE >= KERNEL_VERSION(4,9,0))
static int vidioc_s_std(struct file *file, void *priv, v4l2_std_id id)
{
        struct tw686x_fh *fh   = priv;
        struct tw686x_vdev *dev = fh->dev;

        dvprintk(DPRT_LEVEL0, dev, "%s(%08x)\n", __func__, (u32)id);

        tw686x_set_tvnorm(dev, id);
        if (dev->framerate == 0)
                dev->framerate = TW686X_MAX_FRAMERATE(id);

        return 0;
}

#else
static int vidioc_s_std(struct file *file, void *priv, v4l2_std_id* id)
{
	struct tw686x_fh *fh   = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s(%08x)\n", __func__, (u32)*id);

	tw686x_set_tvnorm(dev, *id);
	if (dev->framerate == 0)
		dev->framerate = TW686X_MAX_FRAMERATE(*id);

	return 0;
}
#endif

static int vidioc_enum_input(struct file *file, void *priv,
			     struct v4l2_input *i)
{
	unsigned int n;
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;
	u32 vstatus = 0;

	dvprintk(DPRT_LEVEL0, dev, "%s(%d-%d)\n", __func__, i->index, dev->input);

	n = i->index;
	if (tw686x_bcsi)
		n -= 1;

	if (dev->channel_id < TW686X_DECODER_COUNT) {
		if (n >= TW6864_MUX_COUNT)
			return -EINVAL;
	} else {
		return -EINVAL;
	}

	memset(i, 0, sizeof(*i));
	i->index = n;
	if (tw686x_bcsi)
		i->index += 1;
	i->type = V4L2_INPUT_TYPE_CAMERA;
	sprintf(i->name, "Composite%d", n);
	i->std = TW686X_NORMS;
	if (n == dev->input) {
		vstatus = dev->vstatus;
		if ((vstatus & BIT(7)) != 0)
			i->status |= V4L2_IN_ST_NO_SIGNAL;
		if ((vstatus & BIT(6)) == 0)
			i->status |= V4L2_IN_ST_NO_H_LOCK;
		if ((vstatus & BIT(1)) != 0)
			i->status |= V4L2_IN_ST_NO_COLOR;
	}

	return 0;
}

static int vidioc_g_input(struct file *file, void *priv, unsigned int *i)
{
	struct tw686x_fh *fh   = priv;
	struct tw686x_vdev *dev= fh->dev;

	*i = dev->input;

	dvprintk(DPRT_LEVEL0, dev, "%s() returns %d\n", __func__, *i);

	return 0;
}

static int vidioc_s_input(struct file *file, void *priv, unsigned int i)
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	dvprintk(DPRT_LEVEL0, dev, "%s(%d)\n", __func__, i);

	if (dev->channel_id < TW686X_DECODER_COUNT) {
		if (i >= TW6864_MUX_COUNT) {
			dvprintk(1, dev, "%s(%d) -EINVAL\n", __func__, i);
			return -EINVAL;
		}
	} else if (i >= TW2865_MUX_COUNT) {
		dvprintk(1, dev, "%s(%d) -EINVAL\n", __func__, i);
		return -EINVAL;
	}

///////// MUTEX LOCK OR SPIN
	mutex_lock(&dev->lock);
	dev->input = i;
	tw686x_dev_set_mux(dev, i);
	mutex_unlock(&dev->lock);

	return 0;
}

/*
static int vidioc_queryctrl(struct file *file, void *priv,
			    struct v4l2_queryctrl *c)
{
	struct tw686x_fh *fh   = priv;
	struct tw686x_vdev *dev= fh->dev;
	const struct v4l2_queryctrl *ctrl;

	dvprintk(DPRT_LEVEL0, dev, "%s()\n", __func__);

	if ((c->id <  V4L2_CID_BASE || c->id >= V4L2_CID_LASTP1))
		return -EINVAL;
	ctrl = ctrl_by_id(c->id);
	*c = (NULL != ctrl) ? *ctrl : no_ctrl;

	return 0;
}
*/

static int vidioc_g_ctrl(struct file *file, void *priv,
			 struct v4l2_control *c)
{
	struct tw686x_fh *fh   = priv;
	struct tw686x_vdev *dev= fh->dev;
	const struct v4l2_queryctrl* ctrl;

	ctrl = ctrl_by_id(c->id);
	if (ctrl == NULL)
		return -EINVAL;
	switch (c->id) {
	case V4L2_CID_BRIGHTNESS:
		c->value = fh->ctl_bright;
		break;
	case V4L2_CID_HUE:
		c->value = fh->ctl_hue;
		break;
	case V4L2_CID_CONTRAST:
		c->value = fh->ctl_contrast;
		break;
	case V4L2_CID_SATURATION:
		c->value = fh->ctl_saturation;
		break;
	default:
		return -EINVAL;
	}

	dvprintk(DPRT_LEVEL0, dev, "%s(id=%x) return %d\n", __func__, c->id, c->value);

	return 0;
}

static int vidioc_s_ctrl(struct file *file, void *priv,
			 struct v4l2_control *c)
{
	const struct v4l2_queryctrl* ctrl;
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;

	mutex_lock(&dev->lock);
	ctrl = ctrl_by_id(c->id);
	if (ctrl == NULL) {
		mutex_unlock(&dev->lock);
		return -EINVAL;
	}

	dvprintk(DPRT_LEVEL0, dev, "set_control name=%s val=%d\n",ctrl->name,c->value);

	switch (ctrl->type) {
	case V4L2_CTRL_TYPE_BOOLEAN:
	case V4L2_CTRL_TYPE_MENU:
	case V4L2_CTRL_TYPE_INTEGER:
		if (c->value < ctrl->minimum)
			c->value = ctrl->minimum;
		if (c->value > ctrl->maximum)
			c->value = ctrl->maximum;
		break;
	default:
		/* nothing */;
	};
	switch (c->id) {
	case V4L2_CID_BRIGHTNESS:
		fh->ctl_bright = c->value;
		dev->ctl_bright = fh->ctl_bright;
		tw686x_dev_set_bright(dev, fh->ctl_bright);
		break;
	case V4L2_CID_HUE:
		fh->ctl_hue = c->value;
		dev->ctl_hue = fh->ctl_hue;
		tw686x_dev_set_hue(dev, fh->ctl_hue);
		break;
	case V4L2_CID_CONTRAST:
		fh->ctl_contrast = c->value;
		dev->ctl_contrast = fh->ctl_contrast;
		tw686x_dev_set_contrast(dev, fh->ctl_contrast);
		break;
	case V4L2_CID_SATURATION:
		fh->ctl_saturation = c->value;
		dev->ctl_saturation = fh->ctl_saturation;
		tw686x_dev_set_saturation(dev, fh->ctl_saturation);
		break;
	default:
        break;
	}
	mutex_unlock(&dev->lock);

	return 0;
}

#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
static int vidioc_g_register(struct file *file, void *priv,
			     struct v4l2_dbg_register *reg)
#else
static int vidioc_g_register(struct file *file, void *priv,
			     struct v4l2_register *reg)
#endif
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;
	struct tw686x_chip *chip = dev->chip;

#if(LINUX_VERSION_CODE >= KERNEL_VERSION(4,9,0))

#elif(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
	if (!v4l2_chip_match_host(&reg->match))
		return -EINVAL;
#else
	if (!v4l2_chip_match_host(reg->match_type, reg->match_chip))
		return -EINVAL;
#endif

	if (reg->reg >= 0x800)
		return -EINVAL;

	reg->reg &= ~0x03;

#ifdef CONFIG_VIDEO_ADV_DEBUG
	call_all(dev, core, g_register, reg);
#else
	reg->val = tw_read( reg->reg );
#endif

	//dvprintk(1, dev, "%s(0x%08x) = 0x%08x\n", __func__, (u32)reg->reg, (u32)reg->val);

	return 0;
}

#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
static int vidioc_s_register(struct file *file, void *priv,
			     struct v4l2_dbg_register *reg)
#else
static int vidioc_s_register(struct file *file, void *priv,
			     struct v4l2_register *reg)
#endif
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;
	struct tw686x_chip *chip = dev->chip;

	//dvprintk(1, dev, "%s(0x%08x, 0x%08x)\n", __func__, (u32)reg->reg, (u32)reg->val);
#if(LINUX_VERSION_CODE >= KERNEL_VERSION(4,9,0))
#elif(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
	if (!v4l2_chip_match_host(&reg->match))
		return -EINVAL;
#else
	if (!v4l2_chip_match_host(reg->match_type, reg->match_chip))
		return -EINVAL;
#endif

	if (reg->reg >= 0x800)
		return -EINVAL;

	reg->reg &= ~0x03;

#ifdef CONFIG_VIDEO_ADV_DEBUG
	call_all(dev, core, s_register, reg);
#else
	tw_write( reg->reg, reg->val );
#endif

	return 0;
}

/* For other private ioctls */
#if(LINUX_VERSION_CODE >= KERNEL_VERSION(4,9,0))
static long vidioc_tw686x(struct file *file, void *priv,
                          bool valid_prio, unsigned int cmd, void *arg)
#elif(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,38))
static long vidioc_tw686x(struct file *file, void *priv,
			  bool valid_prio, int cmd, void *arg)
#elif(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
static long vidioc_tw686x(struct file *file, void *priv,
			  int cmd, void *arg)
#else
static int vidioc_tw686x(struct file *file, void *priv,
			 int cmd, void *arg)
#endif
{
	struct tw686x_fh *fh = priv;
	struct tw686x_vdev *dev = fh->dev;
	long ret = -EINVAL;

	//dvprintk(1, dev, "%s()\n", __func__);

	switch (cmd) {
	case TW686X_S_REGISTER:
		ret = vidioc_s_register(file, priv, arg);
		break;
	case TW686X_G_REGISTER:
		ret = vidioc_g_register(file, priv, arg);
		break;
	case TW686X_S_FRAMERATE:
		dev->framerate = *(long*)arg;
		tw686x_dev_set_framerate(dev, dev->framerate, fh->vidq.field);
		ret = 0;
		break;
	case TW686X_G_FRAMERATE:
		*(long*)arg = dev->framerate;
		ret = 0;
		break;
	case TW686X_G_SIGNAL:
		*(long*)arg = tw686x_dev_get_signal( dev );
		ret = 0;
		break;
	default:
		break;
	}

	return ret;
}


/* ----------------------------------------------------------- */

int tw686x_video_irq(struct tw686x_vdev *dev, u32 dma_status, u32 pb_status)
{
/*liran for debug
    struct tw686x_chip *chip = dev->chip;

    dvprintk(DPRT_LEVEL0, dev, "irq buf=0x%08x\n", ibuf==0 ?
        tw_read(TW6864_R_BDMA(TW6864_R_BDMA_ADDR_P_0, dev->channel_id)) :
        tw_read(TW6864_R_BDMA(TW6864_R_BDMA_ADDR_B_0, dev->channel_id)));
*/
	struct tw686x_chip *chip = dev->chip;

	do_gettimeofday(&dev->lastirq_ts);
	if (dev->buf_needs == 2)
		tw6869_activate_vb(dev, (pb_status >> dev->channel_id) & 1);
	else 
		tw6869_activate_vb(dev, ((pb_status >> dev->channel_id) & 1)*2 +
					((pb_status >> (dev->channel_id+24))
					 & 1));
	wake_up_interruptible_all(&chip->ring_thread_wait);
	
	return 0;
}

int tw686x_video_status(struct tw686x_vdev *dev)
{
	dev->vstatus = tw686x_dev_get_decoderstatus(dev);

	return 0;
}

/* ----------------------------------------------------------- */
/* exported stuff                                              */
#if(LINUX_VERSION_CODE >= KERNEL_VERSION(4,9,0))
static const struct v4l2_file_operations video_fops = {
        .owner         = THIS_MODULE,
        .open          = video_open,
        .release       = video_release,
        .read          = video_read,
        .poll          = video_poll,
        .mmap          = video_mmap,
        .unlocked_ioctl = video_ioctl2
};
#elif(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
static const struct v4l2_file_operations video_fops = {
	.owner	       = THIS_MODULE,
	.open	       = video_open,
	.release       = video_release,
	.read	       = video_read,
	.poll          = video_poll,
	.mmap	       = video_mmap,
	.ioctl	       = video_ioctl2,
};
#else
static const struct file_operations video_fops = {
	.owner	       = THIS_MODULE,
	.open	       = video_open,
	.release       = video_release,
	.read	       = video_read,
	.poll          = video_poll,
	.mmap	       = video_mmap,
	.ioctl	       = video_ioctl2,
	.compat_ioctl  = v4l_compat_ioctl32,
	.llseek        = no_llseek,
};
#endif

static const struct v4l2_ioctl_ops video_ioctl_ops = {
	.vidioc_querycap      = vidioc_querycap,
	.vidioc_enum_fmt_vid_cap  = vidioc_enum_fmt_vid_cap,
	.vidioc_g_fmt_vid_cap     = vidioc_g_fmt_vid_cap,
	.vidioc_try_fmt_vid_cap   = vidioc_try_fmt_vid_cap,
	.vidioc_s_fmt_vid_cap     = vidioc_s_fmt_vid_cap,
	.vidioc_reqbufs       = vidioc_reqbufs,
	.vidioc_querybuf      = vidioc_querybuf,
	.vidioc_qbuf          = vidioc_qbuf,
	.vidioc_dqbuf         = vidioc_dqbuf,
	.vidioc_g_std         = vidioc_g_std,
	.vidioc_s_std         = vidioc_s_std,
	.vidioc_enum_input    = vidioc_enum_input,
	.vidioc_g_input       = vidioc_g_input,
	.vidioc_s_input       = vidioc_s_input,
//	.vidioc_queryctrl     = vidioc_queryctrl,
	.vidioc_g_ctrl        = vidioc_g_ctrl,
	.vidioc_s_ctrl        = vidioc_s_ctrl,
	.vidioc_streamon      = vidioc_streamon,
	.vidioc_streamoff     = vidioc_streamoff,
#ifdef CONFIG_VIDEO_V4L1_COMPAT
	.vidiocgmbuf          = vidiocgmbuf,
#endif
#ifdef CONFIG_VIDEO_ADV_DEBUG
	.vidioc_g_register    = vidioc_g_register,
	.vidioc_s_register    = vidioc_s_register,
#endif
	.vidioc_default       = vidioc_tw686x,
};


#if(LINUX_VERSION_CODE >= KERNEL_VERSION(4,9,0))
static struct video_device tw686x_video_template = {
	.name                 = "tw6869-video",
	.fops                 = &video_fops,
	.minor                = -1,
	.ioctl_ops 	          = &video_ioctl_ops,
	.release                = video_device_release,
	.tvnorms              = TW686X_NORMS
};
#else
static struct video_device tw686x_video_template = {
        .name                 = "tw6869-video",
        .fops                 = &video_fops,
        .minor                = -1,
        .ioctl_ops                = &video_ioctl_ops,
        .release                = video_device_release,
        .tvnorms              = TW686X_NORMS,
        .current_norm         = V4L2_STD_NTSC,
};
#endif

int tw686x_video_register(struct tw686x_vdev *dev)
{
	int err;
	struct video_device *vfd;

	dvprintk(1, dev, "%s()\n", __func__);

	mutex_init(&dev->lock);

	// set default video params
	dev->tvnorm = TW686X_DEFAULT_STANDARD;
	dev->field = TW686X_DEFAULT_FIELD;
	dev->width = TW686X_DEFAULT_WIDTH;
	dev->height = TW686X_DEFAULT_HEIGHT;
	dev->fmt = format_by_fourcc(V4L2_PIX_FMT_YUYV);
	dev->bytesperline = dev->width*2;
	dev->ctl_bright = 0x00;
	dev->ctl_contrast = 0x64;
	dev->ctl_hue = 0x00;
	dev->ctl_saturation = 0x80;
	do_gettimeofday(&dev->lastvb_ts);
	do_gettimeofday(&dev->lastirq_ts);

	// create v4l devices
	vfd = video_device_alloc();
	if (!vfd)
                return -ENOMEM;

	*vfd = tw686x_video_template;
	vfd->v4l2_dev = &dev->chip->v4l2_dev;
	snprintf(vfd->name, sizeof(vfd->name), "%s %s %d",
	    dev->chip->name, "video", dev->channel_id);
	video_set_drvdata(vfd, dev);

	/* register v4l devices */
	dev->video_dev = vfd;
	err = video_register_device(dev->video_dev, VFL_TYPE_GRABBER,
				    tw686x_vidcount++);
	if (err < 0) {
		printk(KERN_INFO "%s: can't register video device %d\n",
				 dev->chip->name, tw686x_vidcount);
		goto fail_unreg;
	}
#if(LINUX_VERSION_CODE > KERNEL_VERSION(2,6,30))
	printk(KERN_INFO "%s: registered device video %d [v4l2]\n",
	       dev->chip->name, dev->video_dev->num);
#else
	printk(KERN_INFO "%s: registered device video %d [v4l2]\n",
	       dev->chip->name, dev->video_dev->minor & 0x1f);
#endif

	/* initial device configuration */
	tw686x_set_tvnorm(dev, dev->tvnorm);
	tw686x_dev_set_mux(dev, 0);

	dev->fakevb_cpu = dma_alloc_coherent(&dev->chip->pci->dev,
					     TW6869_MAX_VIDEO_BUFFER,
					     &dev->fakevb_dma, GFP_KERNEL);
	if (dev->fakevb_cpu == NULL)
		goto fail_unreg;
	dev->fh = NULL;

	return 0;

fail_unreg:
	tw686x_video_unregister(dev);
	return err;
}

void tw686x_video_unregister(struct tw686x_vdev *dev)
{
	dvprintk(1, dev, "%s()\n", __func__);

	dma_free_coherent(&dev->chip->pci->dev, TW6869_MAX_VIDEO_BUFFER,
			  dev->fakevb_cpu, dev->fakevb_dma);
	if (dev->video_dev) {
		if (dev->video_dev->minor != -1)
			video_unregister_device(dev->video_dev);
		else
			video_device_release(dev->video_dev);
		dev->video_dev = NULL;
	}
}
