static int video_open(struct file *file)
{
        struct tw686x_chip *chip;
        struct tw686x_vdev *h = video_drvdata(file);
        struct tw686x_vdev *dev = NULL;
        struct tw686x_fh *fh;
        struct list_head *list;
        enum v4l2_buf_type type = 0;
        int i = 0;
//      int err;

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


        /* allocate + initialize per filehandle data */
        fh = kzalloc(sizeof(*fh), GFP_KERNEL);
        if (fh == NULL)
                return -ENOMEM;

        spin_lock_init(&fh->slock);
        INIT_LIST_HEAD(&fh->vidq_queued);
        INIT_LIST_HEAD(&fh->vidq_active);
        file->private_data = fh;
        fh->dev = dev;
//      fh->fake_vb = NULL;
        dev->fh = fh;
        dev->dma_started = false;
        dev->vb_count = 0;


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
                videobuf_queue_dma_contig_init_isl(&fh->vidq,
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
                videobuf_queue_dma_contig_init_isl(&fh->vidq,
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
        printk(KERN_ERR "video %d, in video open", dev->channel_id);
        return 0;
}

