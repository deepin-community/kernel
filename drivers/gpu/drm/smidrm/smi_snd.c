// SPDX-License-Identifier: GPL-2.0+
// Copyright (c) 2023, SiliconMotion Inc.


#include "smi_drv.h"

#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/pci.h>
#include <linux/slab.h>

#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/jiffies.h>
#include <linux/timer.h>



#include "smi_snd.h"
#include "ddk768/uda1345.h"
#include "ddk768/wm8978.h"
#include "ddk768/ddk768_reg.h"
#include "ddk768/ddk768_iis.h"
#include "ddk768/ddk768_intr.h"
#include "ddk768/ddk768_power.h"
#include "ddk768/ddk768_chip.h"

#include <drm/drm_crtc_helper.h>


#include "hw768.h"
#include "hw770.h"
#include "ddk770/ddk770_intr.h"



static bool smi_audio_capture_enabled(void)
{
	return audio_en == SMI_AUDIO_WM8978 ||
	       audio_en == SMI_AUDIO_UDA1345;
}

static inline void memcpy32_fromio(void *dst, const void __iomem *src, int count)
{
	/* __ioread32_copy uses 32-bit count values so divide by 4 for
	 * right count in words
	 */
	__ioread32_copy(dst, src, count / 4);
}

static inline void memcpy32_toio(void __iomem *dst, const void *src, int count)
{
	/* __iowrite32_copy uses 32-bit count values so divide by 4 for
	 * right count in words
	 */
	__iowrite32_copy(dst, src, count / 4);
}

static int SMI_AudioInit(struct smi_device *sdev, unsigned long wordLength)
{

	int sample_rate = 48000;

	// Init audio codec. HDMI/DP audio does not use an external codec.
	if(sdev->specId == SPC_SM768)
	{
		if (audio_en == SMI_AUDIO_HDMI)
		{
			printk("Use HDMI Audio\n");
		}
		else if (audio_en == SMI_AUDIO_WM8978)
		{
		printk("Use WM8978 Codec\n");
		if (WM8978_Init())
		{
			printk("Init WM8978 Codec failed\n");
			WM8978_DeInit();
		return -EIO;

		}
		}
		else if (audio_en == SMI_AUDIO_UDA1345)
		{
		printk("Use UDA1345 Codec\n");
		if(uda1345_init())
		 {
		   printk("Init UDA1345 Codec failed\n");
		   uda1345_deinit();
		return -EIO;
		 }
	}

		if (ddk768_getCrystalType())
			sample_rate = 48000;
		else
			sample_rate = 44100;

       	// Set up I2S and GPIO registers to transmit/receive data.
        iisOpen(wordLength, sample_rate);
		//Set I2S to DMA 256 DWord from SRAM starting at location 0 of SRAM
		iisTxDmaSetup(0,SRAM_SECTION_SIZE);

	}
	else if(sdev->specId == SPC_SM770)
	{
		if (audio_en == SMI_AUDIO_HDMI) {
			printk("Use HDMI/DP Audio\n");
		} else if (audio_en == SMI_AUDIO_WM8978) {
			printk("Use ddk770_WM8978 Codec\n");
			if (ddk770_WM8978_Init())
			{
				printk("Init ddk770_WM8978 Codec failed\n");
				ddk770_WM8978_DeInit();
		return -EIO;

			}
		}

		hw770_AudioInit(wordLength, sample_rate);
	}

    return 0;
}


/*
 * This function call iis driver interface iisStart() to start play audio. 
 */
static int SMI_AudioStart(struct smi_device *sdev)
{
	if(sdev->specId == SPC_SM768)
	{
		if (audio_en == SMI_AUDIO_UDA1345)
		{
	    uda1345_setpower(ADCOFF_DACON);
		uda1345_setmute(NO_MUTE);
	}

	HDMI_Audio_Unmute();

	iisStart();
	}
	else if(sdev->specId == SPC_SM770)
	{
         hw770_AudioStart();
	}
	
    return 0;
}

/*
 * Stop audio. 
 */
static int SMI_AudioStop(struct smi_device *sdev)
{

    if(sdev->specId == SPC_SM768)
	{
		if (audio_en == SMI_AUDIO_UDA1345)
		{
		uda1345_setmute(MUTE);
		uda1345_setpower(ADCOFF_DACOFF);
	}

	HDMI_Audio_Mute();
	
	iisStop();
	}
	else if(sdev->specId == SPC_SM770)
	{
        hw770_AudioStop();
	}
	
    return 0;
}

static int SMI_AudioDeinit(struct smi_device *sdev)
{
	if (sdev->specId == SPC_SM768)
	{
		iisStop();

		if (audio_en == SMI_AUDIO_WM8978)
		{
			WM8978_DeInit();
		}
		else if (audio_en == SMI_AUDIO_UDA1345)
		{
			uda1345_deinit();
		}

		sb_IRQMask(SB_IRQ_VAL_I2S);
		iisClearRawInt();
		ddk768_enableI2S(0);
	}
	else if (sdev->specId == SPC_SM770)
	{
		if (audio_en == SMI_AUDIO_WM8978)
			ddk770_WM8978_DeInit();

		hw770_AudioDeinit();
	}

	return 0;
}

static u8  VolAuDrvToCodec(u16 audrv)
{
	u8 codecdb,map;
    if(audrv == 0x8000)
        return 0x3b;

    codecdb = (audrv >> 8);

    if(codecdb < 0x80)
        map = (0x1f - (codecdb >> 2));
    else
        map = (0x5f - (codecdb >> 2));
    return map;
}


static int snd_falconi2s_info_hw_volume(struct snd_kcontrol *kcontrol,
				     struct snd_ctl_elem_info *uinfo)
{
	dbg_msg("snd_falconi2s_info_hw_volume\n");
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 1;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 0x1f;
	return 0;
}

static int snd_falconi2s_get_hw_play_volume(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct sm768chip *chip = kcontrol->private_data;
	dbg_msg("snd_falconi2s_get_hw_volume\n");
	
	ucontrol->value.integer.value[0] = chip->playback_vol;
	
	return 0;
}
static int snd_falconi2s_put_hw_play_volume(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{

	struct sm768chip *chip = kcontrol->private_data;
	int changed = 0;
	u8 vol;
	dbg_msg("snd_falconi2s_put_hw_volume:%ld\n", ucontrol->value.integer.value[0]);

	if (chip->playback_vol!= ucontrol->value.integer.value[0]) 
	{
		vol = chip->playback_vol = ucontrol->value.integer.value[0];

		if(chip->chipId == SPC_SM768)
		{
			if (audio_en == SMI_AUDIO_WM8978)
			{	
			WM8978_HPvol_Set(VolAuDrvToCodec(vol), VolAuDrvToCodec(vol));
			WM8978_SPKvol_Set(VolAuDrvToCodec(vol));
			}
			else if (audio_en == SMI_AUDIO_UDA1345)
			{
			uda1345_setvolume(VolAuDrvToCodec(vol));
		}
		}	
		else if(chip->chipId == SPC_SM770)
		{
			if (audio_en == SMI_AUDIO_WM8978) {
				ddk770_WM8978_HPvol_Set(VolAuDrvToCodec(vol), VolAuDrvToCodec(vol));
				ddk770_WM8978_SPKvol_Set(VolAuDrvToCodec(vol));
			}
		}

		changed = 1;
	}

	return changed;

}


static int snd_falconi2s_get_hw_capture_volume(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct sm768chip *chip = kcontrol->private_data;
	dbg_msg("snd_falconi2s_get_hw_volume\n");
	
	ucontrol->value.integer.value[0] = chip->capture_vol;
	
	return 0;
}
static int snd_falconi2s_put_hw_capture_volume(struct snd_kcontrol *kcontrol,
				    struct snd_ctl_elem_value *ucontrol)
{
	struct sm768chip *chip = kcontrol->private_data;
	int changed = 0;
	u8 vol;
	dbg_msg("snd_falconi2s_put_hw_volume:%ld\n", ucontrol->value.integer.value[0]);


	if (chip->capture_vol!= ucontrol->value.integer.value[0]) 
	{
		vol = chip->capture_vol = ucontrol->value.integer.value[0];

		if(chip->chipId == SPC_SM768)
		{
			if (audio_en == SMI_AUDIO_WM8978)
			{
					WM8978_HPvol_Set(VolAuDrvToCodec(vol), VolAuDrvToCodec(vol));
					WM8978_SPKvol_Set(VolAuDrvToCodec(vol));
			}
			else if (audio_en == SMI_AUDIO_UDA1345)
			{
					uda1345_setvolume(VolAuDrvToCodec(vol));
		}
	    }
		else if(chip->chipId == SPC_SM770)
		{
			if (audio_en == SMI_AUDIO_WM8978) {
				ddk770_WM8978_HPvol_Set(VolAuDrvToCodec(vol), VolAuDrvToCodec(vol));
				ddk770_WM8978_SPKvol_Set(VolAuDrvToCodec(vol));
			}
		}		

		changed = 1;
	}

	return changed;
	
}


static struct snd_kcontrol_new falconi2s_vol[] = {
 {
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name = "Playback Volume",
		.info = snd_falconi2s_info_hw_volume,
		.get = snd_falconi2s_get_hw_play_volume,
		.put = snd_falconi2s_put_hw_play_volume,
		.private_value = 0,

},
{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name = "Capture Volume",
		.info = snd_falconi2s_info_hw_volume,
		.get = snd_falconi2s_get_hw_capture_volume,
		.put = snd_falconi2s_put_hw_capture_volume,
		.private_value = 0,
},
};
  
/* hardware definition */
static struct snd_pcm_hardware snd_falconi2s_playback_hw = {
	.info = (SNDRV_PCM_INFO_MMAP |
                   SNDRV_PCM_INFO_INTERLEAVED |
                   SNDRV_PCM_INFO_BLOCK_TRANSFER |
		 SNDRV_PCM_INFO_MMAP_VALID),
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	//this value means both of 44100 and 48000 can work
	.rates = SNDRV_PCM_RATE_48000,
	.rate_min = 48000,
	.rate_max = 48000,
	.channels_min = 2,
	.channels_max = 2,
	//actually total length should less than 4096*1024.
	.buffer_bytes_max = P_PERIOD_BYTE * P_PERIOD_MAX,
	.period_bytes_min = P_PERIOD_BYTE,
	.period_bytes_max = P_PERIOD_BYTE,
	.periods_min =	  P_PERIOD_MIN,
	.periods_max =	  P_PERIOD_MAX,
};

/* hardware definition */
static struct snd_pcm_hardware snd_falconi2s_capture_hw = {
	.info = (SNDRV_PCM_INFO_MMAP |
                   SNDRV_PCM_INFO_INTERLEAVED |
                   SNDRV_PCM_INFO_BLOCK_TRANSFER |
		 SNDRV_PCM_INFO_MMAP_VALID),
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	.rates = SNDRV_PCM_RATE_48000,
	.rate_min = 48000,
	.rate_max = 48000,
	.channels_min = 2,
	.channels_max = 2,
	//actually total length should less than 4096*1024.
	.buffer_bytes_max = P_PERIOD_BYTE * P_PERIOD_MAX,
	.period_bytes_min = P_PERIOD_BYTE,
	.period_bytes_max = P_PERIOD_BYTE,
	.periods_min =	  P_PERIOD_MIN,
	.periods_max =	  P_PERIOD_MAX,

};

static void smi_audio_hw_stop(struct sm768chip *chip)
{
	unsigned long flags;

	spin_lock_irqsave(&chip->lock, flags);
	chip->irq_enabled = false;
	if (chip->hw_initialized) {
		if (chip->sdev->specId == SPC_SM770)
			ddk770_sb_IRQMask(SM770_SB_IRQ_VAL_I2S);
		else
			sb_IRQMask(SB_IRQ_VAL_I2S);
	}
	spin_unlock_irqrestore(&chip->lock, flags);
	if (chip->irq >= 0)
		synchronize_irq(chip->irq);

	if (chip->hw_initialized) {
		SMI_AudioStop(chip->sdev);
		SMI_AudioDeinit(chip->sdev);
		chip->hw_initialized = false;
	}
}

/* Detach first, then wait for copying and period notification to finish. */
static void smi_audio_quiesce_stream(struct snd_pcm_substream *substream)
{
	struct sm768chip *chip = snd_pcm_substream_chip(substream);
	unsigned long flags;

	spin_lock_irqsave(&chip->lock, flags);
	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK)
		chip->play_substream = NULL;
	else
		chip->capture_substream = NULL;
	spin_unlock_irqrestore(&chip->lock, flags);
	if (chip->irq >= 0)
		synchronize_irq(chip->irq);
}

  /* open callback */
static int snd_falconi2s_playback_open(struct snd_pcm_substream *substream)
{
	substream->runtime->hw = snd_falconi2s_playback_hw;
	return 0;
}

  /* close callback */
static int snd_falconi2s_playback_close(struct snd_pcm_substream *substream)
{
	smi_audio_quiesce_stream(substream);
	return 0;
}

  /* open callback */
static int snd_falconi2s_capture_open(struct snd_pcm_substream *substream)
{
	substream->runtime->hw = snd_falconi2s_capture_hw;
	return 0;
}

  /* close callback */
static int snd_falconi2s_capture_close(struct snd_pcm_substream *substream)
{
	smi_audio_quiesce_stream(substream);
	return 0;
}

  /* hw_params callback */
static int snd_falconi2s_pcm_hw_params(struct snd_pcm_substream *substream,
                               struct snd_pcm_hw_params *hw_params)
{
	smi_audio_quiesce_stream(substream);
	dbg_msg("snd_falconi2s_pcm_hw_params,malloc:%d\n",params_buffer_bytes(hw_params));

	return snd_pcm_lib_malloc_pages(substream,
                                     params_buffer_bytes(hw_params));
}

  /* hw_free callback */
static int snd_falconi2s_pcm_hw_free(struct snd_pcm_substream *substream)
{
	smi_audio_quiesce_stream(substream);
	dbg_msg("snd_falconi2s_pcm_hw_free\n");
	return snd_pcm_lib_free_pages(substream);
}

  /* prepare callback */
static int snd_falconi2s_pcm_prepare(struct snd_pcm_substream *substream)
{
	struct sm768chip *chip = snd_pcm_substream_chip(substream);
	struct snd_pcm_runtime *runtime = substream->runtime;
	unsigned long flags;

	smi_audio_quiesce_stream(substream);
	if (!runtime->dma_area || runtime->dma_bytes < P_PERIOD_BYTE)
		return -EINVAL;
	spin_lock_irqsave(&chip->lock, flags);
	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		chip->ppointer = 0;
		chip->play_substream = substream;
	} else {
		chip->cpointer = 0;
		chip->capture_substream = substream;
	}
	spin_unlock_irqrestore(&chip->lock, flags);
	return 0;
}

/* trigger callback */
static int snd_falconi2s_pcm_playback_trigger(struct snd_pcm_substream *substream,
                                    int cmd)
{
	struct sm768chip *chip = snd_pcm_substream_chip(substream);
	dbg_msg("snd_falconi2s_pcm_trigger\n");
	dbg_msg("substream:%p\n",substream);

	
	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:			
		dbg_msg("PLAY SNDRV_PCM_TRIGGER_START\n");
		memset32((void *)((unsigned long)chip->pvReg + SRAM_OUTPUT_BASE), 0, SRAM_OUTPUT_SIZE/4);
		break;
	case SNDRV_PCM_TRIGGER_STOP:
		dbg_msg("PLAY SNDRV_PCM_TRIGGER_STOP\n");
		break;
	default:
		return -EINVAL;
	}
	
	
	return 0;
}


 static int snd_falconi2s_pcm_capture_trigger(struct snd_pcm_substream *substream,
									  int cmd)
 {
  	struct sm768chip *chip = snd_pcm_substream_chip(substream);
	dbg_msg("snd_falconi2s_pcm_trigger\n");
	dbg_msg("substream:%p\n",substream);

	

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:		
		dbg_msg("CAPTURE SNDRV_PCM_TRIGGER_START\n");
		memset32((void *)((unsigned long)chip->pvReg + SRAM_INPUT_BASE), 0, SRAM_INPUT_SIZE/4);
		break;
	case SNDRV_PCM_TRIGGER_STOP:
		dbg_msg("CAPTURE SNDRV_PCM_TRIGGER_STOP\n");
		break;
	default:
		return -EINVAL;
	}

	
	return 0;
 }

 static int snd_falconi2s_pcm_trigger(struct snd_pcm_substream *substream, int cmd)
 {
	 
	  if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK)
		  return snd_falconi2s_pcm_playback_trigger(substream, cmd);
	  else
		  return snd_falconi2s_pcm_capture_trigger(substream, cmd);
 }



  /* pointer callback */
  static snd_pcm_uframes_t
snd_falconi2s_pcm_pointer(struct snd_pcm_substream *substream)
{
	struct sm768chip *chip = snd_pcm_substream_chip(substream);
	snd_pcm_uframes_t value = 0;

	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK)
		value = bytes_to_frames(substream->runtime, READ_ONCE(chip->ppointer));
	else
		value = bytes_to_frames(substream->runtime, READ_ONCE(chip->cpointer));
	
	return value;
}

  /* operators */
static struct snd_pcm_ops snd_falconi2s_playback_ops = {
          .open =        snd_falconi2s_playback_open,
          .close =       snd_falconi2s_playback_close,
          .ioctl =       snd_pcm_lib_ioctl,
          .hw_params =   snd_falconi2s_pcm_hw_params,
          .hw_free =     snd_falconi2s_pcm_hw_free,
          .prepare =     snd_falconi2s_pcm_prepare,
          .trigger =     snd_falconi2s_pcm_trigger,
          .pointer =     snd_falconi2s_pcm_pointer,
  };

  /* operators */
static struct snd_pcm_ops snd_falconi2s_capture_ops = {
          .open =        snd_falconi2s_capture_open,
          .close =       snd_falconi2s_capture_close,
          .ioctl =       snd_pcm_lib_ioctl,
          .hw_params =   snd_falconi2s_pcm_hw_params,
          .hw_free =     snd_falconi2s_pcm_hw_free,
          .prepare =     snd_falconi2s_pcm_prepare,
          .trigger =     snd_falconi2s_pcm_trigger,
          .pointer =     snd_falconi2s_pcm_pointer,
  };




static int snd_falconi2s_free(struct sm768chip *chip)
{
	smi_audio_hw_stop(chip);
	if (chip->irq >= 0)
		free_irq(chip->irq, chip);
	chip->card->private_data = NULL;
	kfree(chip);
	return 0;
}

/* component-destructor
* (see "Management of Cards and Components")
*/
static int snd_falconi2s_dev_free(struct snd_device *device)
{
	return snd_falconi2s_free(device->device_data);
}


static struct snd_pcm_substream *snd_smi_play_copy_data(struct sm768chip *chip,int sramTxSection)
{
	struct snd_pcm_substream *play_substream;
	struct snd_pcm_runtime *play_runtime;
	unsigned char *dma_area;
	size_t dma_bytes;
	unsigned long offset;

	play_substream = chip->play_substream;

	if (play_substream == NULL) {
		memset32(chip->pvReg + SRAM_OUTPUT_BASE +
			 SRAM_SECTION_SIZE * sramTxSection, 0x00, P_PERIOD_BYTE / 4);
		return 0;
	}

	if (!snd_pcm_running(play_substream)) {
		return 0;
	}
	play_runtime = play_substream->runtime;

	/* Keep one buffer-size snapshot for the copy and pointer wrap. */
	dma_bytes = READ_ONCE(play_runtime->dma_bytes);
	dma_area = READ_ONCE(play_runtime->dma_area);
	if (!dma_area || dma_bytes < P_PERIOD_BYTE)
		return 0;

	offset = chip->ppointer;
	if (offset > dma_bytes - P_PERIOD_BYTE)
		offset = 0;
	memcpy32_toio(chip->pvReg + SRAM_OUTPUT_BASE + SRAM_SECTION_SIZE * sramTxSection,
		      dma_area + offset, P_PERIOD_BYTE);
	/* offset + one period is at most dma_bytes, so one subtraction wraps. */
	offset += P_PERIOD_BYTE;
	if (offset >= dma_bytes)
		offset -= dma_bytes;
	chip->ppointer = offset;
	return play_substream;
}

static struct snd_pcm_substream *snd_smi_capture_copy_data(struct sm768chip *chip,int sramTxSection)
{
	struct snd_pcm_substream *capture_substream;
	struct snd_pcm_runtime *capture_runtime;
	unsigned char *dma_area;
	size_t dma_bytes;
	unsigned long offset;

	capture_substream = chip->capture_substream;

	if (capture_substream == NULL) {
		memset32((chip->pvReg + SRAM_INPUT_BASE +
			 SRAM_SECTION_SIZE * sramTxSection), 0x00, P_PERIOD_BYTE / 4);
		return 0;
	}

	if (!snd_pcm_running(capture_substream)) {
		return 0;
	}
	capture_runtime = capture_substream->runtime;

	/* Keep one buffer-size snapshot for the copy and pointer wrap. */
	dma_bytes = READ_ONCE(capture_runtime->dma_bytes);
	dma_area = READ_ONCE(capture_runtime->dma_area);
	if (!dma_area || dma_bytes < P_PERIOD_BYTE)
		return 0;

	offset = chip->cpointer;
	if (offset > dma_bytes - P_PERIOD_BYTE)
		offset = 0;

	memcpy32_fromio(dma_area + offset,
			chip->pvReg + SRAM_INPUT_BASE + SRAM_SECTION_SIZE * sramTxSection,
			P_PERIOD_BYTE);
	/* offset + one period is at most dma_bytes, so one subtraction wraps. */
	offset += P_PERIOD_BYTE;
	if (offset >= dma_bytes)
		offset -= dma_bytes;
	chip->cpointer = offset;
	return capture_substream;
}


/*
 * interrupt handler
 */
static irqreturn_t snd_smi770_interrupt(int irq, void *dev_id)
{
	struct sm768chip *chip = dev_id;
	struct snd_pcm_substream *play, *capture = NULL;
	int section;

	if (!chip)
		return IRQ_NONE;
	spin_lock(&chip->lock);
	if (!chip->irq_enabled || !hw770_check_iis_interrupt()) {
		spin_unlock(&chip->lock);
		return IRQ_NONE;
	}
	ddk770_iisClearRawInt();
	section = (ddk770_iisDmaPointer() >= 255) ? 0 : 1;
	play = snd_smi_play_copy_data(chip, section);
	if (smi_audio_capture_enabled())
		capture = snd_smi_capture_copy_data(chip, section);
	spin_unlock(&chip->lock);

	/* ALSA calls .pointer/.trigger here: do not hold chip->lock. */
	if (play)
		snd_pcm_period_elapsed(play);
	if (capture)
		snd_pcm_period_elapsed(capture);
	return IRQ_HANDLED;
}




/*
 * interrupt handler
 */
static irqreturn_t snd_smi_interrupt(int irq, void *dev_id)
{
	struct sm768chip *chip = dev_id;
	struct snd_pcm_substream *play, *capture = NULL;
	int section;

	if (!chip)
		return IRQ_NONE;
	spin_lock(&chip->lock);
	if (!chip->irq_enabled || !hw768_check_iis_interrupt()) {
		spin_unlock(&chip->lock);
		return IRQ_NONE;
	}
	iisClearRawInt();
	section = (iisDmaPointer() >= 255) ? 0 : 1;
	play = snd_smi_play_copy_data(chip, section);
	if (smi_audio_capture_enabled())
		capture = snd_smi_capture_copy_data(chip, section);
	spin_unlock(&chip->lock);

	/* ALSA calls .pointer/.trigger here: do not hold chip->lock. */
	if (play)
		snd_pcm_period_elapsed(play);
	if (capture)
		snd_pcm_period_elapsed(capture);
	return IRQ_HANDLED;
}
  /* chip-specific constructor
   * (see "Management of Cards and Components")
   */
static int snd_falconi2s_create(struct snd_card *card,
                                         struct drm_device *dev,
                                         struct sm768chip **smichip)
{
	int err;
	unsigned long flags;
	struct pci_dev *pdev;
	struct smi_device *smi_device = dev->dev_private;
	struct sm768chip *chip;
	static struct snd_device_ops ops = {
		.dev_free = snd_falconi2s_dev_free,
	};

	pdev = to_pci_dev(dev->dev);

	*smichip = NULL;

	/* allocate a chip-specific data with zero filled */
	chip = kzalloc(sizeof(*chip), GFP_KERNEL);
	if (chip == NULL)
		return -ENOMEM;

	chip->chipId = smi_device->specId;
	chip->card = card;
	chip->sdev = smi_device;
	chip->irq = -1;
	spin_lock_init(&chip->lock);

	err = snd_device_new(card, SNDRV_DEV_LOWLEVEL, chip, &ops);
	if (err < 0) {
		kfree(chip);
		return err;
	}
	card->private_data = chip;

	//map register
	chip->vidreg_start = smi_device->rmmio_base;
	chip->vidreg_size = smi_device->rmmio_size;
	dbg_msg("Audio MMIO phyAddr = 0x%lx\n",chip->vidreg_start);

	chip->pvReg = smi_device->rmmio;
	dbg_msg("Audio MMIO virtual addr = %p\n",chip->pvReg);

	//map video memory.
	chip->vidmem_start = smi_device->vram_base;
	chip->vidmem_size = 0x200000;   // change the video memory temperarily

	dbg_msg("video memory phyAddr = 0x%lx, size = (Dec)%ld bytes\n",
		chip->vidmem_start,chip->vidmem_size);

	chip->pvMem = smi_device->vram;
	dbg_msg("Audio video memory virtual addr = %p\n",chip->pvMem);

	dbg_msg("Audio pci irq :%d\n",pdev->irq);

	if (smi_device->specId == SPC_SM770)
		ddk770_sb_IRQMask(SM770_SB_IRQ_VAL_I2S);
	else
		sb_IRQMask(SB_IRQ_VAL_I2S);
	err = SMI_AudioInit(smi_device,SAMPLE_BITS);
	if (err) {
		dev_err(&pdev->dev, "Audio init failed!\n");

		return err;
	}
	chip->hw_initialized = true;
	SMI_AudioStart(smi_device);

	//clear SRAM
	memset32(chip->pvReg + SRAM_OUTPUT_BASE, 0, SRAM_TOTAL_SIZE/4);

	if(smi_device->specId == SPC_SM770){
		ddk770_iisClearRawInt();

	//Setup ISR. The ISR will move more data from DDR to SRAM.
		if (request_irq(pdev->irq, snd_smi770_interrupt, IRQF_SHARED,
			KBUILD_MODNAME, chip)) {
			dev_err(&pdev->dev, "unable to grab IRQ %d\n", pdev->irq);

			return -EBUSY;
		}

		chip->irq = pdev->irq;
		spin_lock_irqsave(&chip->lock, flags);
		chip->irq_enabled = true;
		ddk770_sb_IRQUnmask(21);
		spin_unlock_irqrestore(&chip->lock, flags);

	}else{
		iisClearRawInt();//clear int
		//Setup ISR. The ISR will move more data from DDR to SRAM.
	if (request_irq(pdev->irq, snd_smi_interrupt, IRQF_SHARED,
		KBUILD_MODNAME, chip)) {
		dev_err(&pdev->dev, "unable to grab IRQ %d\n", pdev->irq);

		return -EBUSY;
	}
	chip->irq = pdev->irq;
	spin_lock_irqsave(&chip->lock, flags);
	chip->irq_enabled = true;
	sb_IRQUnmask(SB_IRQ_VAL_I2S);
	spin_unlock_irqrestore(&chip->lock, flags);
	}

#if LINUX_VERSION_CODE <= KERNEL_VERSION(3,18,0)
	snd_card_set_dev(card, &pdev->dev);
#endif

	*smichip = chip;
	return 0;
}



int smi_audio_init(struct drm_device *dev)
{
	int idx, err;
	int capture_count = smi_audio_capture_enabled() ? 1 : 0;
	struct pci_dev *pdev;
	struct smi_device *sdev = dev->dev_private;
	struct snd_pcm *pcm;
	struct snd_card *card;
	struct sm768chip *chip;

	pdev = to_pci_dev(dev->dev);
	sdev->card = NULL;

	err = snd_card_new(&pdev->dev, SNDRV_DEFAULT_IDX1, SNDRV_DEFAULT_STR1, THIS_MODULE, 0, &card);

	if (err < 0)
		return err;

	err = snd_falconi2s_create(card, dev, &chip);

	if (err < 0)
		goto err_card;

	strcpy(card->driver, "smi-audio");
	strcpy(card->shortname, "smi-audio");
	strcpy(card->longname, "SiliconMotion Audio");

	err = snd_pcm_new(card, "smiaudio_pcm", 0, 1, capture_count, &pcm);
	if (err < 0)
		goto err_card;
	pcm->private_data = chip;

	/* set operators */
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_PLAYBACK,
                          &snd_falconi2s_playback_ops);
	if (capture_count)
		snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_CAPTURE,
				&snd_falconi2s_capture_ops);

	snd_pcm_lib_preallocate_pages_for_all(pcm, SNDRV_DMA_TYPE_DEV,
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 5, 0)
					      &pdev->dev,
#else
					      snd_dma_pci_data(pdev),
#endif
						P_PERIOD_BYTE*P_PERIOD_MIN, P_PERIOD_BYTE*P_PERIOD_MAX);

	strcpy(card->mixername, "SiliconMotion Audio Mixer Control");

	for (idx = 0; idx < (capture_count ? ARRAY_SIZE(falconi2s_vol) : 1); idx++) {
		if ((err = snd_ctl_add(card,snd_ctl_new1(&falconi2s_vol[idx], chip))) < 0)

			goto err_card;
	}

	err = snd_card_register(card);
	if (err < 0)
		goto err_card;

	sdev->card = card;
	return 0;

err_card:
	snd_card_free(card);
	return err;
}

void smi_audio_remove(struct drm_device *dev)
{
	struct smi_device *sdev = dev->dev_private;
	struct snd_card *card = sdev->card;

	if (!card)
		return;
	snd_card_disconnect(card);
	smi_audio_hw_stop(card->private_data);
	sdev->card = NULL;
	snd_card_free(card);
}

void smi_audio_resume(struct smi_device *sdev)
{
	struct sm768chip *chip;
	unsigned long flags;
	int err;

	if (!sdev->card)
		return;
	chip = sdev->card->private_data;
	if (chip->hw_initialized)
		return;
	err = SMI_AudioInit(sdev,SAMPLE_BITS);
	if (err) {
		dev_warn(sdev->dev->dev, "Audio resume failed: %d\n", err);
		return;
	}
	chip->hw_initialized = true;
	SMI_AudioStart(sdev);

	spin_lock_irqsave(&chip->lock, flags);
	chip->irq_enabled = true;
	if(sdev->specId == SPC_SM770)
		ddk770_sb_IRQUnmask(21);
	else
	sb_IRQUnmask(SB_IRQ_VAL_I2S);
	spin_unlock_irqrestore(&chip->lock, flags);
}


void smi_audio_suspend(struct smi_device *sdev)
{
	if (sdev->card)
		smi_audio_hw_stop(sdev->card->private_data);
}

