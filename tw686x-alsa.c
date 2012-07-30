/*
 *
 * Driver for Intersil|Techwell TW6869 based DVR cards
 *
 * (c) 2011-12 liran <jli11@intersil.com> [Intersil|Techwell China]
 *
 *  Leonid Moiseev [TNS Russia]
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
 *
 *  Thanks to yiliang for variable audio packet length and more audio
 *  formats support.
 */

#include <linux/module.h>
#include <sound/core.h>
#include <sound/control.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/initval.h>

#include "tw686x.h"
#include "tw686x-device.h"
#include "tw686x-reg.h"

MODULE_DESCRIPTION("alsa driver module for tw6869 based DVR cards");
MODULE_AUTHOR("Leonid Moiseev <Leonid.Moiseev@tns-global.ru>\n"
              "liran <jli11@intersil.com>");
MODULE_LICENSE("GPL");

//static long tw686x_audio_nr = 0;

/*
 * PCM structure
 */

struct tw686x_pcm {
	struct tw686x_adev *dev;

	spinlock_t lock;

//        unsigned char   *buf;
        dma_addr_t      dma;
        unsigned int 	read_offset;
//        unsigned int    pb_flag;
        unsigned int    period_idx;

//	struct snd_pcm_substream *substream;
};


/*
 * tw686x audio DMA IRQ handler
 *
 *   Called whenever we get an tw686x audio interrupt
 *   Handles shifting between the 2 buffers, manages the read counters,
 *   and notifies ALSA when periods elapse
 *
 */

static void tw686x_alsa_advance_one_period(struct tw686x_pcm *pcm)
{
        struct tw686x_adev *dev = pcm->dev;

        pcm->read_offset = pcm->period_idx * dev->blksize;
        pcm->period_idx++;
        if (pcm->period_idx == dev->blocks)
            pcm->period_idx = 0;

  // configure the next DMA buffer
  // period_idx - 1, just transferred,
  // period_idx,     being transferred
  // period_idx + 1, next buffer
        pcm->dma += dev->blksize;
        if (pcm->period_idx + 1 == dev->blocks)
            pcm->dma -= dev->bufsize;
//        printk(KERN_ERR "in advance period: period_idx-%d; read_offset-%d; dev_blksize-%d; pcm_dma-%X", pcm->period_idx, pcm->read_offset, dev->blksize, pcm->dma);
}


void tw686x_alsa_irq(struct tw686x_adev *dev, u32 dma_status, u32 pb_status, int ch)
{
        struct snd_pcm_str *pstr = &dev->snd_pcm->streams[SNDRV_PCM_STREAM_CAPTURE];
        struct snd_pcm_substream *ss;
        struct tw686x_pcm *pcm;
        int pb;

//        printk(KERN_ERR "in alsa tw686x_alsa_irq: before cycle, channel - %d", ch);
        for (ss = pstr->substream; ss != NULL; ss = ss->next) {
            if (snd_pcm_substream_chip(ss) != NULL && snd_pcm_substream_chip(ss) != dev
                && ss->number == ch)
                break;
        }
        if (ss == NULL) {
            printk(KERN_ERR "problem: wrong irq for channel %d", ch);
            return;
        }


///// return error if ss is NULL


        // 0 - p; 1 - b
        pb = (pb_status>>(ss->number+TW686X_AUDIO_BEGIN)) & 1;


        /* next block addr */

        /* update status & wake waiting readers */
        pcm = snd_pcm_substream_chip(ss);
        tw686x_alsa_advance_one_period(pcm);
/*
        if (pcm->pb_flag != pb) {
            printk(KERN_ERR "pb flag mismatch");

            tw686x_dev_set_adma_buffer (dev, pcm->dma, pcm->pb_flag, ch);
            tw686x_alsa_advance_one_period(pcm);
            pcm->pb_flag = 1 - pcm->pb_flag;

            snd_pcm_period_elapsed(ss);
        }
*/

        tw686x_dev_set_adma_buffer(dev, pcm->dma, pb, ch);
//        printk(KERN_ERR "in alsa irq; channel-%d, pb-%d, dma-%X", ch, pb, pcm->dma);
//        pcm->pb_flag = 1 - pcm->pb_flag;

        snd_pcm_period_elapsed(ss);
}



static int snd_card_tw686x_capture_trigger(struct snd_pcm_substream * substream,
					  int cmd)
{
        struct tw686x_pcm *pcm = snd_pcm_substream_chip(substream);
        struct tw686x_adev *dev = pcm->dev;
        int err = 0;

        spin_lock(&pcm->lock);
        switch (cmd) {
            case SNDRV_PCM_TRIGGER_START:
		/* start dma */
//                pcm->pb_flag = 0;
                tw686x_dev_run_audio(dev, true, substream->number);
                break;
            case SNDRV_PCM_TRIGGER_STOP:
		/* stop dma */
		tw686x_dev_run_audio(dev, false, substream->number);
                break;
            default:
		err = -EINVAL;
	}
        spin_unlock(&pcm->lock);

	return err;
}


static int snd_card_tw686x_capture_prepare(struct snd_pcm_substream * ss)
{
	return 0;
}


static snd_pcm_uframes_t
snd_card_tw686x_capture_pointer(struct snd_pcm_substream * substream)
{
        struct tw686x_pcm *pcm = snd_pcm_substream_chip(substream);
        struct snd_pcm_runtime *runtime = substream->runtime;
//        snd_printk(KERN_ERR "in pcm pointer, period_size - %d, buffer_size - %d, frames - %d", runtime->period_size, runtime->buffer_size, bytes_to_frames(runtime, dev->read_offset));

        return bytes_to_frames(runtime, pcm->read_offset);
}



static struct snd_pcm_hardware snd_card_tw686x_capture =
{
        .info =     (SNDRV_PCM_INFO_MMAP | SNDRV_PCM_INFO_INTERLEAVED |
                                 SNDRV_PCM_INFO_BLOCK_TRANSFER |
                                 SNDRV_PCM_INFO_MMAP_VALID),
  .formats = SNDRV_PCM_FMTBIT_S16_LE,
  .rates = SNDRV_PCM_RATE_KNOT,
  .rate_min = 8000,
  .rate_max = 48000,
  .channels_min = 1,
  .channels_max = 1,
  .buffer_bytes_max = 4096,
  .period_bytes_min = 1024,
  .period_bytes_max = 1024,
  .periods_min = AUDIO_PERIODS_MAX,
  .periods_max = AUDIO_PERIODS_MAX,
};


static int snd_card_tw686x_hw_params(struct snd_pcm_substream * substream,
				      struct snd_pcm_hw_params * hw_params)
{
        struct tw686x_pcm *pcm = snd_pcm_substream_chip(substream);
        struct tw686x_adev *dev = pcm->dev;
        int err;

        if (atomic_read(&dev->snd_users) == 1) {
            atomic_set(&dev->hw_set, 1);
            dev->blocks = params_periods(hw_params);
            dev->blksize = params_period_bytes(hw_params);
            dev->bufsize = dev->blocks * dev->blksize;
            dev->rate = params_rate(hw_params);
            dev->bits = (params_format(hw_params) == SNDRV_PCM_FORMAT_S8) ? 8 : 16;
//            printk(KERN_ERR "in alsa hw params: first run: periods-%d, period_size (blksize)-%d, bufsize-%d, rate-%d, bits-%d, format-%d",
//                             dev->blocks, dev->blksize, dev->bufsize, dev->rate, dev->bits, params_format(hw_params));
            tw686x_dev_set_audio(dev->chip, dev->rate, dev->bits, 1, dev->blksize);
        }
       
        // allocate buffer for substream
        err = snd_pcm_lib_malloc_pages(substream, params_buffer_bytes(hw_params));
        if (err < 0)
            return err;

//        pcm->pb_flag = 0;
        pcm->period_idx = 0;
//        pcm->dma = substream->runtime->dma_area;
        pcm->dma = substream->runtime->dma_addr;


        //set hardware p-buffer and b-buffer
        tw686x_dev_set_adma_buffer(dev, pcm->dma, 0, substream->number);
        pcm->dma += dev->blksize;
        tw686x_dev_set_adma_buffer(dev, pcm->dma, 1, substream->number);

//       printk(KERN_ERR "hw_params: substream dma_area-%X, dma_addr-%X, dma_bytes-%d, params_period_bytes-%d", substream->runtime->dma_area, substream->runtime->dma_addr, substream->runtime->dma_bytes, params_period_bytes(hw_params));

        return err;
}


static int snd_card_tw686x_hw_free(struct snd_pcm_substream * substream)
{
//        struct tw686x_pcm *pcm = snd_pcm_substream_chip(substream);
//        struct tw686x_adev *dev = pcm->dev;

//        pcm->dma = NULL;
//        tw686x_dev_set_adma_buffer(dev, NULL, 0, substream->number);
//        tw686x_dev_set_adma_buffer(dev, NULL, 1, substream->number);
        return snd_pcm_lib_free_pages(substream);
}


static int snd_card_tw686x_capture_open(struct snd_pcm_substream * substream)
{
	struct snd_pcm_runtime *runtime = substream->runtime;
	struct tw686x_pcm *pcm;
	struct tw686x_adev *dev = snd_pcm_substream_chip(substream);
	int err;

	if (!dev) {
		printk(KERN_ERR "BUG: tw686x can't find device struct."
				" Can't proceed with open\n");
		return -ENODEV;
	}

	pcm = kzalloc(sizeof(*pcm), GFP_KERNEL);
	if (pcm == NULL)
		return -ENOMEM;

	pcm->dev = dev;
	spin_lock_init(&pcm->lock);

        snd_pcm_substream_chip(substream) = pcm; 
	runtime->hw = snd_card_tw686x_capture;

//        atomic_inc(&dev->snd_users);


        if (atomic_inc_return(&dev->snd_users) != 1) {
            if ((err = snd_pcm_hw_constraint_minmax(substream->runtime, SNDRV_PCM_HW_PARAM_RATE,
                                                   dev->rate, dev->rate)) < 0)
                return err;
/*
            if ((err = snd_pcm_hw_constraint_minmax(substream->runtime, SNDRV_PCM_HW_PARAM_SAMPLE_BITS,
                                                   dev->bits, dev->bits)) < 0)
                printk(KERN_ERR "bits");
                return err;
            if ((err = snd_pcm_hw_constraint_minmax(substream->runtime, SNDRV_PCM_HW_PARAM_PERIODS,
                                                   dev->blocks, dev->blocks)) < 0)
                printk(KERN_ERR "periods");
                return err;
            if ((err = snd_pcm_hw_constraint_minmax(substream->runtime, SNDRV_PCM_HW_PARAM_PERIOD_BYTES,
                                                   dev->blksize, dev->blksize)) < 0)
                printk(KERN_ERR "period bytes");
                return err;
*/
        }

        if ((err = snd_pcm_hw_constraint_integer(runtime, SNDRV_PCM_HW_PARAM_PERIODS)) < 0)
            return err;
        if ((err = snd_pcm_hw_constraint_step(runtime, 0, SNDRV_PCM_HW_PARAM_PERIODS, 2)) < 0)
            return err;

	return 0;
}


static int snd_card_tw686x_capture_close(struct snd_pcm_substream * substream)
{
        struct tw686x_pcm *pcm = snd_pcm_substream_chip(substream);
        struct tw686x_adev *dev = pcm->dev;
        snd_pcm_substream_chip(substream) = pcm->dev;


        // if device is no more used, we can set hw parameters again
        if (atomic_dec_return(&dev->snd_users) == 0)
            atomic_set(&dev->hw_set, 0);

        kfree(pcm);
//        printk(KERN_ERR "capture close: after hw_free, snd_users-%d, hw_set-%d", dev->snd_users, dev->hw_set);
        return 0;
}


static struct snd_pcm_ops snd_card_tw686x_capture_ops = {
	.open =			snd_card_tw686x_capture_open,
	.close =		snd_card_tw686x_capture_close,
	.ioctl =		snd_pcm_lib_ioctl,
	.hw_params =	snd_card_tw686x_hw_params,
	.hw_free =		snd_card_tw686x_hw_free,
	.prepare =		snd_card_tw686x_capture_prepare,
	.trigger =		snd_card_tw686x_capture_trigger,
	.pointer =		snd_card_tw686x_capture_pointer,
};


/* Mixer */
static int tw6869_capture_volume_info(struct snd_kcontrol *kcontrol,
                                        struct snd_ctl_elem_info *info)
{
        info->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
        info->count = 1;
        info->value.integer.min = 0;
        info->value.integer.max = 7;
        info->value.integer.step = 1;

        return 0;
}


static int tw6869_capture_volume_get(struct snd_kcontrol *kcontrol,
                                       struct snd_ctl_elem_value *value)
{
        struct tw686x_adev *dev = snd_kcontrol_chip(kcontrol);
        u8 ch = value->id.numid - 1;

        value->value.integer.value[0] = tw6869_get_audio_gain(dev, ch);

        return 0;
}


static int tw6869_capture_volume_put(struct snd_kcontrol *kcontrol,
                                       struct snd_ctl_elem_value *value)
{
        struct tw686x_adev *dev = snd_kcontrol_chip(kcontrol);
        u8 ch = value->id.numid - 1;
        u8 old_val;

        old_val = tw6869_get_audio_gain(dev, ch);
        if (old_val == value->value.integer.value[0])
            return 0;

        tw6869_set_audio_gain(dev, ch, value->value.integer.value[0]);

        return 1;
}


static struct snd_kcontrol_new tw6869_capture_volume = {
        .iface = SNDRV_CTL_ELEM_IFACE_MIXER,
        .name = "Capture Volume",
        .info = tw6869_capture_volume_info,
        .get = tw6869_capture_volume_get,
        .put = tw6869_capture_volume_put,
};


static int snd_card_tw686x_pcm_init(struct tw686x_adev *dev)
{
	struct snd_pcm *snd_pcm;
        struct snd_pcm_substream *ss;
	int err;
        int i;

	if ((err = snd_pcm_new(dev->snd_card, "TW6869 PCM", 0, 0, dev->chip->aud_count, &snd_pcm)) < 0)
            return err;
	snd_pcm_set_ops(snd_pcm, SNDRV_PCM_STREAM_CAPTURE, &snd_card_tw686x_capture_ops);
        snd_pcm_chip(snd_pcm) = dev;
	snd_pcm->info_flags = 0;
	strcpy(snd_pcm->name, "TW6869 PCM");

        for (i = 0, ss = snd_pcm->streams[SNDRV_PCM_STREAM_CAPTURE].substream; ss; ss = ss->next, i++)
                sprintf(ss->name, "Video input #%d Audio", i);

        err = snd_pcm_lib_preallocate_pages_for_all(snd_pcm,
                                        SNDRV_DMA_TYPE_DEV,
                                        snd_dma_pci_data(dev->chip->pci),
                                        TW686X_MAX_AUDIO_BUFFER, TW686X_MAX_AUDIO_BUFFER);
//        printk(KERN_ERR "in pcm init: preallocated bytes-%d", TW686X_MAX_AUDIO_BUFFER);

        if (err < 0)
            return err;

        dev->snd_pcm = snd_pcm;

	return 0;
}


int tw686x_alsa_create(struct tw686x_adev *dev)
{
        static struct snd_device_ops ops = { NULL };
	struct snd_card *card = NULL;
        struct snd_kcontrol_new kctl;
	int err;

        atomic_set(&dev->snd_users, 0);
        atomic_set(&dev->hw_set, 0);

	err = snd_card_create(-1, NULL, THIS_MODULE, 0, &card);
	if (err < 0)
            return err;

        dev->snd_card = card;

        strcpy(card->driver, "TW6869");
        strcpy(card->shortname, "TW6869");
        sprintf(card->longname, "%s at 0x%p irq %d",
                dev->chip->name, dev->chip->bmmio, dev->chip->pci->irq);


        /* Mixer controls */
        strcpy(card->mixername, "TW6869");
        kctl = tw6869_capture_volume;
        kctl.count = dev->chip->aud_count;
        err = snd_ctl_add(card, snd_ctl_new1(&kctl, dev));
        if (err < 0)
            return err;
 

        snd_card_set_dev(card, &dev->chip->pci->dev);
        err = snd_device_new(card, SNDRV_DEV_LOWLEVEL, dev, &ops);
        if (err < 0)
            goto __nodev;

	mutex_init(&dev->lock);

	if ((err = snd_card_tw686x_pcm_init(dev)) < 0)
		goto __nodev;

	if ((err = snd_card_register(card)) == 0)
	    return 0;

__nodev:
	snd_card_free(card);
	return err;
}

int tw686x_alsa_free(struct tw686x_adev *dev)
{
        if(dev->snd_card) {
            snd_card_free(dev->snd_card);
            dev->snd_card = NULL;
        }

	return 1;
}
