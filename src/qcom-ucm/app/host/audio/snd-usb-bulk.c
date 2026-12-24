#include <linux/kthread.h>
#include <linux/miscdevice.h>
#include <linux/usb.h>
#include <sound/core.h>
#include <sound/pcm.h>

#define FRAMES 480

struct audio {
    struct usb_device *usb;
    struct snd_pcm *pcm;
    struct task_struct *thread;
    wait_queue_head_t wait;
    unsigned long active;
    snd_pcm_uframes_t pos[2];
    u8 packet[1 + FRAMES * 4];
};

static int pcm_open(struct snd_pcm_substream *s)
{
    unsigned channels = s->stream ? 1 : 2;
    s->runtime->hw = (struct snd_pcm_hardware) {
        .info = SNDRV_PCM_INFO_INTERLEAVED | SNDRV_PCM_INFO_MMAP | SNDRV_PCM_INFO_MMAP_VALID,
        .formats = SNDRV_PCM_FMTBIT_S16_LE,
        .rates = SNDRV_PCM_RATE_48000,
        .rate_min = 48000, .rate_max = 48000,
        .channels_min = channels, .channels_max = channels,
        .buffer_bytes_max = 131072,
        .period_bytes_min = FRAMES * channels * 2,
        .period_bytes_max = 32768,
        .periods_min = 2, .periods_max = 64,
    };
    int err = snd_pcm_hw_constraint_integer(s->runtime, SNDRV_PCM_HW_PARAM_PERIODS);
    return err < 0 ? err : snd_pcm_hw_constraint_step(s->runtime, 0, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, FRAMES);
}

static int pcm_close(struct snd_pcm_substream *s)
{
    return 0;
}

static int prepare(struct snd_pcm_substream *s)
{
    struct audio *a = snd_pcm_substream_chip(s);
    a->pos[s->stream] = 0;
    return 0;
}

static int trigger(struct snd_pcm_substream *s, int cmd)
{
    struct audio *a = snd_pcm_substream_chip(s);
    switch (cmd) {
    case SNDRV_PCM_TRIGGER_START:
        set_bit(s->stream, &a->active);
        wake_up(&a->wait);
        return 0;
    case SNDRV_PCM_TRIGGER_STOP:
    case SNDRV_PCM_TRIGGER_SUSPEND:
        clear_bit(s->stream, &a->active);
        return 0;
    default:
        return -EINVAL;
    }
}

static snd_pcm_uframes_t position(struct snd_pcm_substream *s)
{
    struct audio *a = snd_pcm_substream_chip(s);
    return a->pos[s->stream];
}

static const struct snd_pcm_ops ops = {
    .open = pcm_open,
    .close = pcm_close,
    .prepare = prepare,
    .trigger = trigger,
    .pointer = position,
};

static void transfer(struct audio *a, int dir, int error)
{
    struct snd_pcm_substream *s = a->pcm->streams[dir].substream;
    snd_pcm_stream_lock_irq(s);
    if (!test_bit(dir, &a->active))
        goto out;
    if (error)
        snd_pcm_stop(s, SNDRV_PCM_STATE_XRUN);
    else {
        struct snd_pcm_runtime *r = s->runtime;
        snd_pcm_uframes_t pos = a->pos[dir];
        u8 *buf = r->dma_area + frames_to_bytes(r, pos);
        if (dir)
            memcpy(buf, a->packet, FRAMES * 2);
        else
            memcpy(a->packet + 1, buf, FRAMES * 4);
        pos += FRAMES;
        a->pos[dir] = pos == r->buffer_size ? 0 : pos;
        if (!(pos % r->period_size))
            snd_pcm_period_elapsed_under_stream_lock(s);
    }
out:
    snd_pcm_stream_unlock_irq(s);
}

static int stream(void *data)
{
    struct audio *a = data;
    ktime_t next = 0;
    while (!kthread_should_stop()) {
        int len, err;
        unsigned long mask = READ_ONCE(a->active);
        if (!mask) {
            wait_event(a->wait, kthread_should_stop() || READ_ONCE(a->active));
            next = ktime_get();
            continue;
        }
        memset(a->packet, 0, sizeof(a->packet));
        a->packet[0] = 0xa0 | mask;
        if (mask & 1)
            transfer(a, SNDRV_PCM_STREAM_PLAYBACK, 0);
        err = usb_bulk_msg(a->usb, usb_sndbulkpipe(a->usb, 3), a->packet, sizeof(a->packet), &len, 300);
        if (!err && (mask & 2)) {
            err = usb_bulk_msg(a->usb, usb_rcvbulkpipe(a->usb, 3), a->packet, FRAMES * 2, &len, 300);
            if (!err && len != FRAMES * 2)
                err = -EIO;
            if (!err)
                transfer(a, SNDRV_PCM_STREAM_CAPTURE, 0);
        }
        if (err) {
            for (int i = 0; i < 2; ++i)
                if (mask & BIT(i))
                    transfer(a, i, err);
        }
        next = ktime_add_ms(next, 10);
        if (ktime_ms_delta(ktime_get(), next) > 20)
            next = ktime_get();
        set_current_state(TASK_INTERRUPTIBLE);
        schedule_hrtimeout(&next, HRTIMER_MODE_ABS);
    }
    return 0;
}

static int probe(struct usb_interface *intf, const struct usb_device_id *id)
{
    struct snd_card *card;
    int err = snd_card_new(&intf->dev, -1, "USBBulk", THIS_MODULE, sizeof(struct audio), &card);
    if (err)
        return err;
    struct audio *a = card->private_data;
    a->usb = interface_to_usbdev(intf);
    init_waitqueue_head(&a->wait);
    strscpy(card->driver, "USB-Bulk");
    snprintf(card->longname, sizeof(card->longname), "USB Audio (%s)", a->usb->product);
    strscpy(card->shortname, card->longname);
    err = snd_pcm_new(card, card->shortname, 0, 1, 1, &a->pcm);
    if (err)
        goto fail;
    a->pcm->private_data = a;
    strscpy(a->pcm->name, card->shortname);
    for (int i = 0; i < 2; ++i)
        snd_pcm_set_ops(a->pcm, i, &ops);
    err = snd_pcm_set_managed_buffer_all(a->pcm, SNDRV_DMA_TYPE_VMALLOC, NULL, 0, 0);
    if (err)
        goto fail;
    a->thread = kthread_run(stream, a, "usb-audio");
    if (IS_ERR(a->thread)) {
        err = PTR_ERR(a->thread);
        goto fail;
    }
    err = snd_card_register(card);
    if (err) {
        kthread_stop(a->thread);
        goto fail;
    }
    usb_set_intfdata(intf, card);
    return 0;
fail:
    snd_card_free(card);
    return err;
}

static void disconnect(struct usb_interface *intf)
{
    struct snd_card *card = usb_get_intfdata(intf);
    struct audio *a = card->private_data;
    kthread_stop(a->thread);
    snd_card_disconnect(card);
    snd_card_free_when_closed(card);
}

static const struct usb_device_id ids[] = {
#define AUDIO_ID(pid) { USB_DEVICE_INTERFACE_NUMBER(0x22d9, pid, 2) }
    AUDIO_ID(0x8770), AUDIO_ID(0x8771), AUDIO_ID(0x8772), AUDIO_ID(0x8773),
    AUDIO_ID(0x8774), AUDIO_ID(0x8775), AUDIO_ID(0x8776), AUDIO_ID(0x8777),
    AUDIO_ID(0x8778), AUDIO_ID(0x8779), AUDIO_ID(0x877a), AUDIO_ID(0x877b),
    {}
};
MODULE_DEVICE_TABLE(usb, ids);

static struct usb_driver driver = {
    .name = "snd-usb-bulk",
    .id_table = ids,
    .probe = probe,
    .disconnect = disconnect,
};

static atomic_t busy = ATOMIC_INIT(0);

static int enable(struct inode *inode, struct file *file)
{
    if (atomic_xchg(&busy, 1))
        return -EBUSY;
    int err = usb_register(&driver);
    if (err)
        atomic_set(&busy, 0);
    return err;
}

static int disable(struct inode *inode, struct file *file)
{
    usb_deregister(&driver);
    atomic_set(&busy, 0);
    return 0;
}

static const struct file_operations control = {
    .owner = THIS_MODULE,
    .open = enable,
    .release = disable,
};

static struct miscdevice device = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "usb-bulk-audio",
    .fops = &control,
};
module_misc_device(device);
MODULE_DESCRIPTION("USB bulk PCM audio");
MODULE_LICENSE("GPL");
