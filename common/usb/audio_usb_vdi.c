/* asteroids: USB sound cards (headsets, DACs, adapters with a headphone jack) for HarmonyOS's audio HDI, as the
 * adapter "usb" the donor's audio policy already describes (audio_policy_config.xml, devices DEVICE_TYPE_USB_ARM_HEADSET:
 * played by the CPU, not by an audio DSP). The kernel's snd-usb-audio is the driver; this is a VDI adapter on its PCM
 * devices, with the ALSA ioctls directly, as Android's USB audio HAL does through tinyalsa.
 *
 * How a headset gets here: usb_service announces the device, audio_policy (AudioUsbManager) finds its card in
 * /proc/asound by bus and device number, asks "need_change_usb_device#C<card>D0" (false: it isn't Huawei's DSP path),
 * loads this adapter, asks "get_usb_info#C<card>D0" for the rate and format and opens the streams with the address
 * "card=<n>;device=0". docs/usb.md.
 *
 * Kept as the card has it: the hardware volume and its switches (HarmonyOS's volume is applied in software). Not here:
 * phone calls over the cellular modem, which would need the ADSP's USB path (gaps.md I7); calls in apps work. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "audio_usb_vdi.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>

#define LOG(...) fprintf(stderr, "USB_AUDIO " __VA_ARGS__)
#define STALL_MS 500            /* a card that takes or gives nothing for this long is an error, not a wait */

struct usb_adapter {
    struct IAudioAdapterVdi api;
    int streams;
    volatile int mic_mute;
};
struct pcm {
    int fd, capture, card, device;
    unsigned rate, channels, format, bytes;     /* the card's side; bytes: of one sample */
    unsigned buffer;                            /* frames */
};
struct stream {
    union { struct IAudioRenderVdi render; struct IAudioCaptureVdi capture; } api;      /* first */
    struct usb_adapter *adapter;
    pthread_mutex_t lock;
    struct pcm pcm;
    struct AudioSampleAttributesVdi attrs;
    unsigned in_bytes;          /* of one sample on HarmonyOS's side */
    int running, muted, gone;
    float volume;
    uint64_t frames;
};

static int unsupported(void *self, ...) { (void)self; return -ENOTSUP; }

/* ---- PCM devices ---- */

static struct snd_mask *mask(struct snd_pcm_hw_params *p, int k) { return &p->masks[k - SNDRV_PCM_HW_PARAM_FIRST_MASK]; }
static struct snd_interval *interval(struct snd_pcm_hw_params *p, int k)
{ return &p->intervals[k - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL]; }
static void any(struct snd_pcm_hw_params *p)
{
    memset(p, 0, sizeof *p);
    for (int k = SNDRV_PCM_HW_PARAM_FIRST_MASK; k <= SNDRV_PCM_HW_PARAM_LAST_MASK; k++) memset(mask(p, k)->bits, 0xff, 8);
    for (int k = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; k <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; k++) interval(p, k)->max = UINT_MAX;
    p->rmask = ~0u;
    p->info = ~0u;
}
static void set_mask(struct snd_pcm_hw_params *p, int k, unsigned bit)
{
    memset(mask(p, k)->bits, 0, sizeof mask(p, k)->bits);
    mask(p, k)->bits[bit / 32] = 1u << (bit % 32);
}
static void set_int(struct snd_pcm_hw_params *p, int k, unsigned v)
{ interval(p, k)->min = interval(p, k)->max = v; interval(p, k)->integer = 1; }

static const struct { unsigned alsa, bytes; enum AudioFormatVdi vdi; const char *name; } FORMATS[] = {
    { SNDRV_PCM_FORMAT_S16_LE, 2, AUDIO_VDI_FORMAT_TYPE_PCM_16_BIT, "AUDIO_FORMAT_PCM_16_BIT" },
    { SNDRV_PCM_FORMAT_S24_3LE, 3, AUDIO_VDI_FORMAT_TYPE_PCM_24_BIT, "AUDIO_FORMAT_PCM_24_BIT_PACKED" },
    { SNDRV_PCM_FORMAT_S32_LE, 4, AUDIO_VDI_FORMAT_TYPE_PCM_32_BIT, "AUDIO_FORMAT_PCM_32_BIT" },
};
#define NFORMATS (int)(sizeof FORMATS / sizeof FORMATS[0])
static const unsigned RATES[] = { 48000, 44100, 96000, 32000, 16000, 24000, 192000, 8000 };
#define NRATES (int)(sizeof RATES / sizeof RATES[0])

/* Whether the card takes this combination; channels 0: any. */
static int takes(int fd, unsigned rate, unsigned format, unsigned channels)
{
    struct snd_pcm_hw_params p;
    any(&p);
    set_mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    set_mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, format);
    set_int(&p, SNDRV_PCM_HW_PARAM_RATE, rate);
    if (channels) set_int(&p, SNDRV_PCM_HW_PARAM_CHANNELS, channels);
    return ioctl(fd, SNDRV_PCM_IOCTL_HW_REFINE, &p) == 0;
}
/* The rate and format offered to HarmonyOS: 48 kHz and 16 bits if the card has them, else its nearest. */
static int choose(int fd, unsigned *rate, int *format)
{
    for (int r = 0; r < NRATES; r++) for (int f = 0; f < NFORMATS; f++)
        if (takes(fd, RATES[r], FORMATS[f].alsa, 0)) { *rate = RATES[r]; *format = f; return 0; }
    return -ENOTSUP;
}
static int open_node(int card, int device, int capture)
{
    char path[64];
    snprintf(path, sizeof path, "/dev/snd/pcmC%dD%d%c", card, device, capture ? 'c' : 'p');
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    return fd < 0 ? -errno : fd;
}
/* The first of 2, 1, then more channels the card has: a headset's microphone is mostly mono, and some interfaces only
 * open with all their channels. */
static unsigned channels_for(int fd, unsigned rate, unsigned format)
{
    static const unsigned N[] = { 2, 1, 4, 6, 8 };
    for (unsigned i = 0; i < sizeof N / sizeof N[0]; i++) if (takes(fd, rate, format, N[i])) return N[i];
    return 0;
}
/* Opens and sets up p (card, device and capture are given) for the caller's rate and format. */
static int pcm_open(struct pcm *p, unsigned rate, int format)
{
    struct snd_pcm_hw_params hw;
    struct snd_pcm_sw_params sw;
    int fd = open_node(p->card, p->device, p->capture), rc = 0;
    if (fd < 0) return fd;
    /* The format as given, else a wider one: the samples are converted. */
    int f = format;
    while (f < NFORMATS && !takes(fd, rate, FORMATS[f].alsa, 0)) f++;
    if (f == NFORMATS) { close(fd); return -ENOTSUP; }
    p->format = FORMATS[f].alsa; p->bytes = FORMATS[f].bytes; p->rate = rate;
    p->channels = channels_for(fd, rate, p->format);
    if (!p->channels) { close(fd); return -ENOTSUP; }
    for (int exact = 1; exact >= 0; exact--) {
        any(&hw);
        set_mask(&hw, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
        set_mask(&hw, SNDRV_PCM_HW_PARAM_FORMAT, p->format);
        set_mask(&hw, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
        set_int(&hw, SNDRV_PCM_HW_PARAM_RATE, rate);
        set_int(&hw, SNDRV_PCM_HW_PARAM_CHANNELS, p->channels);
        if (exact) {            /* 10 ms periods, 80 ms in all: audio_server moves 20 ms at a time */
            set_int(&hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, rate / 100);
            set_int(&hw, SNDRV_PCM_HW_PARAM_PERIODS, 8);
        } else {                /* the card's own idea, up to 200 ms */
            interval(&hw, SNDRV_PCM_HW_PARAM_BUFFER_SIZE)->max = rate / 5;
        }
        rc = ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) ? -errno : 0;
        if (!rc) break;
    }
    if (rc) { close(fd); return rc; }
    p->buffer = interval(&hw, SNDRV_PCM_HW_PARAM_BUFFER_SIZE)->min;
    unsigned period = interval(&hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE)->min;
    memset(&sw, 0, sizeof sw);
    sw.tstamp_mode = SNDRV_PCM_TSTAMP_ENABLE;
    sw.period_step = 1;
    sw.avail_min = period;
    sw.start_threshold = p->capture ? 1 : p->buffer / 2;
    sw.stop_threshold = p->buffer;
    sw.boundary = p->buffer;
    while (sw.boundary * 2 <= (snd_pcm_uframes_t)(LONG_MAX - p->buffer)) sw.boundary *= 2;
    if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) || ioctl(fd, SNDRV_PCM_IOCTL_PREPARE)) { rc = -errno; close(fd); return rc; }
    p->fd = fd;
    LOG("open card=%d device=%d %s rate=%u channels=%u bytes=%u period=%u buffer=%u\n", p->card, p->device,
        p->capture ? "capture" : "playback", rate, p->channels, p->bytes, period, p->buffer);
    return 0;
}
/* Moves n frames, waiting for the card; an under- or overrun is repaired once per wait. */
static int pcm_move(struct pcm *p, void *data, unsigned n)
{
    unsigned char *b = data;
    while (n) {
        struct snd_xferi x = { .buf = b, .frames = n };
        int rc = ioctl(p->fd, p->capture ? SNDRV_PCM_IOCTL_READI_FRAMES : SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) ? errno : 0;
        if (!rc) { n -= (unsigned)x.result; b += (size_t)x.result * p->channels * p->bytes; continue; }
        if (rc == EINTR) continue;
        if (rc == EPIPE || rc == ESTRPIPE || rc == EBADFD) {
            if (rc == ESTRPIPE) while (ioctl(p->fd, SNDRV_PCM_IOCTL_RESUME) && errno == EAGAIN) usleep(10000);
            if (ioctl(p->fd, SNDRV_PCM_IOCTL_PREPARE)) return -errno;
            continue;
        }
        if (rc != EAGAIN) return -rc;
        struct pollfd w = { p->fd, p->capture ? POLLIN : POLLOUT, 0 };
        rc = poll(&w, 1, STALL_MS);
        if (rc == 0) return -ETIMEDOUT;
        if (rc < 0 && errno != EINTR) return -errno;
        if (w.revents & POLLNVAL) return -ENODEV;
        if (w.revents & (POLLERR | POLLHUP)) {      /* a run to repair, or the card was pulled */
            struct snd_pcm_status s;
            if (ioctl(p->fd, SNDRV_PCM_IOCTL_STATUS, &s)) return -errno;
            if (s.state == SNDRV_PCM_STATE_DISCONNECTED) return -ENODEV;
            if (ioctl(p->fd, SNDRV_PCM_IOCTL_PREPARE)) return -errno;
        }
    }
    return 0;
}

/* ---- Samples: little-endian, left-aligned in an int32 in between ---- */

static int32_t load(const unsigned char *p, unsigned bytes)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < bytes; i++) v |= (uint32_t)p[i] << (8 * (4 - bytes + i));
    return (int32_t)v;
}
static void store(unsigned char *p, unsigned bytes, int32_t v)
{ for (unsigned i = 0; i < bytes; i++) p[i] = (unsigned char)((uint32_t)v >> (8 * (4 - bytes + i))); }

/* n frames from one layout to the other. Mono to more: the same everywhere; to mono: the average; more than two
 * channels: the first two are left and right, the rest silent. */
static void convert(const unsigned char *in, unsigned ic, unsigned ib, unsigned char *out, unsigned oc, unsigned ob,
    unsigned n, float gain)
{
    if (ic == oc && ib == ob && gain == 1.0f) { memcpy(out, in, (size_t)n * ic * ib); return; }
    for (; n; n--, in += ic * ib, out += oc * ob) {
        int32_t l = load(in, ib), r = ic > 1 ? load(in + ib, ib) : l;
        if (oc == 1) l = r = (int32_t)(((int64_t)l + r) / 2);
        if (gain != 1.0f) { l = (int32_t)(l * (double)gain); r = (int32_t)(r * (double)gain); }
        for (unsigned c = 0; c < oc; c++) store(out + c * ob, ob, c == 0 ? l : c == 1 ? r : 0);
    }
}

/* ---- Streams ---- */

static int drop(struct stream *s)
{
    int rc = 0;
    pthread_mutex_lock(&s->lock);
    s->running = 0;
    if (s->pcm.fd >= 0) { ioctl(s->pcm.fd, SNDRV_PCM_IOCTL_DROP); rc = ioctl(s->pcm.fd, SNDRV_PCM_IOCTL_PREPARE) ? -errno : 0; }
    pthread_mutex_unlock(&s->lock);
    return rc == -ENODEV ? 0 : rc;      /* pulled out: stopped is what it is */
}
static int go(struct stream *s)
{
    pthread_mutex_lock(&s->lock);
    s->running = 1;
    int rc = s->pcm.capture && ioctl(s->pcm.fd, SNDRV_PCM_IOCTL_START) && errno != EBADFD ? -errno : 0;
    if (rc) s->running = 0;
    pthread_mutex_unlock(&s->lock);
    return rc;
}
/* One transfer in pieces of a buffer; HarmonyOS's data on one side, the card's on the other. */
static int transfer(struct stream *s, unsigned char *data, unsigned len, uint64_t *done)
{
    const unsigned mine = s->in_bytes * s->attrs.channelCount, card = s->pcm.bytes * s->pcm.channels;
    *done = 0;
    if (!len || len % mine) return -EINVAL;
    pthread_mutex_lock(&s->lock);
    int rc = s->gone ? -ENODEV : s->running ? 0 : -EPIPE;
    unsigned n = len / mine, step = s->pcm.rate / 100;
    unsigned char *tmp = rc ? NULL : malloc((size_t)step * card);
    if (!rc && !tmp) rc = -ENOMEM;
    while (!rc && n) {
        unsigned k = n < step ? n : step;
        if (s->pcm.capture) {
            rc = pcm_move(&s->pcm, tmp, k);
            if (!rc) convert(tmp, s->pcm.channels, s->pcm.bytes, data, s->attrs.channelCount, s->in_bytes, k,
                s->muted || s->adapter->mic_mute ? 0.0f : s->volume);
        } else {
            convert(data, s->attrs.channelCount, s->in_bytes, tmp, s->pcm.channels, s->pcm.bytes, k, s->muted ? 0.0f : s->volume);
            rc = pcm_move(&s->pcm, tmp, k);
        }
        if (rc) break;
        data += (size_t)k * mine; n -= k; *done += (uint64_t)k * mine; s->frames += k;
    }
    free(tmp);
    if (rc == -ENODEV && !s->gone) { s->gone = 1; LOG("card %d is gone\n", s->pcm.card); }
    else if (rc && !s->gone) LOG("card %d %s error %d\n", s->pcm.card, s->pcm.capture ? "capture" : "playback", rc);
    pthread_mutex_unlock(&s->lock);
    /* audio_server's thread is paced by the card; without one it would spin until the policy has moved the stream. */
    if (rc) usleep(10000);
    return rc;
}

/* The methods render and capture share, on struct stream. */
static int s_start(void *self) { return go(self); }
static int s_stop(void *self) { return drop(self); }
static int s_flush(void *self)
{
    struct stream *s = self;
    int was = s->running, rc = drop(s);
    return !rc && was ? go(s) : rc;
}
static int s_set_volume(void *self, float v) { if (!(v >= 0 && v <= 1)) return -EINVAL; ((struct stream *)self)->volume = v; return 0; }
static int s_get_volume(void *self, float *v) { if (!v) return -EINVAL; *v = ((struct stream *)self)->volume; return 0; }
static int s_set_mute(void *self, bool m) { ((struct stream *)self)->muted = m; return 0; }
static int s_get_mute(void *self, bool *m) { if (!m) return -EINVAL; *m = ((struct stream *)self)->muted; return 0; }
static int s_frame_size(void *self, uint64_t *n)
{ struct stream *s = self; if (!n) return -EINVAL; *n = s->in_bytes * s->attrs.channelCount; return 0; }
static int s_frame_count(void *self, uint64_t *n) { if (!n) return -EINVAL; *n = ((struct stream *)self)->pcm.rate / 100; return 0; }
static int s_buffer_size(void *self, uint64_t *n)
{ uint64_t a, b; if (!n) return -EINVAL; s_frame_size(self, &a); s_frame_count(self, &b); *n = a * b; return 0; }
static int s_attrs(void *self, struct AudioSampleAttributesVdi *a)
{ if (!a) return -EINVAL; *a = ((struct stream *)self)->attrs; return 0; }
static int s_scene(void *self, const struct AudioSceneDescriptorVdi *scene) { (void)self; return scene ? 0 : -EINVAL; }
static int s_check_scene(void *self, const struct AudioSceneDescriptorVdi *scene, bool *ok)
{ (void)self; if (!scene || !ok) return -EINVAL; *ok = true; return 0; }
static int s_pause_support(void *self, bool *pause, bool *resume)
{ (void)self; if (!pause || !resume) return -EINVAL; *pause = *resume = false; return 0; }
/* Frames heard (or taken) so far: what went through minus what the card still holds. */
static int s_position(void *self, uint64_t *frames, struct AudioTimeStampVdi *time)
{
    struct stream *s = self;
    struct timespec t;
    snd_pcm_sframes_t delay = 0;
    if (!frames || !time) return -EINVAL;
    pthread_mutex_lock(&s->lock);
    if (s->pcm.capture || ioctl(s->pcm.fd, SNDRV_PCM_IOCTL_DELAY, &delay) || delay < 0) delay = 0;
    *frames = s->frames > (uint64_t)delay ? s->frames - (uint64_t)delay : 0;
    clock_gettime(CLOCK_MONOTONIC, &t);
    pthread_mutex_unlock(&s->lock);
    time->tvSec = t.tv_sec; time->tvNSec = t.tv_nsec;
    return 0;
}
static int32_t r_latency(struct IAudioRenderVdi *self, uint32_t *ms)
{ struct stream *s = (void *)self; if (!ms) return -EINVAL; *ms = s->pcm.buffer * 1000 / s->pcm.rate; return 0; }
static int32_t r_frame(struct IAudioRenderVdi *self, const int8_t *data, uint32_t len, uint64_t *done)
{ return data && done ? transfer((void *)self, (unsigned char *)(uintptr_t)data, len, done) : -EINVAL; }
static int32_t r_ramp(struct IAudioRenderVdi *self, float v, uint32_t ms) { return ms ? -ENOTSUP : s_set_volume(self, v); }
static int32_t r_drain(struct IAudioRenderVdi *self, bool *ok) { (void)self; if (!ok) return -EINVAL; *ok = false; return 0; }
static int32_t c_frame(struct IAudioCaptureVdi *self, int8_t *data, uint32_t *len, uint64_t *done)
{
    if (!data || !len || !done) return -EINVAL;
    int rc = transfer((void *)self, (unsigned char *)data, *len, done);
    *len = (uint32_t)*done;
    return rc;
}

/* "card=1;device=0", or the first USB card if the address is empty. */
static int address(const char *desc, int *card, int *device)
{
    *device = 0;
    if (desc && sscanf(desc, "card=%d;device=%d", card, device) >= 1) return 0;
    for (*card = 0; *card < 32; ++*card) {
        char p[64];
        snprintf(p, sizeof p, "/proc/asound/card%d/usbbus", *card);
        if (!access(p, F_OK)) return 0;
    }
    return -ENODEV;
}
static int create(struct usb_adapter *a, const struct AudioDeviceDescriptorVdi *desc,
    const struct AudioSampleAttributesVdi *attrs, int capture, struct stream **out)
{
    int f = 0;
    if (!desc || !attrs || !out) return -EINVAL;
    *out = NULL;
    LOG("create %s desc=%s pins=0x%x type=%u rate=%u channels=%u format=%u\n", capture ? "capture" : "render",
        desc->desc ? desc->desc : "", (unsigned)desc->pins, (unsigned)attrs->type, attrs->sampleRate, attrs->channelCount,
        (unsigned)attrs->format);
    while (f < NFORMATS && FORMATS[f].vdi != attrs->format) f++;
    if (f == NFORMATS || !attrs->sampleRate || attrs->channelCount < 1 || attrs->channelCount > 2 || attrs->isBigEndian)
        return -ENOTSUP;
    struct stream *s = calloc(1, sizeof *s);
    if (!s) return -ENOMEM;
    s->adapter = a; s->attrs = *attrs; s->in_bytes = FORMATS[f].bytes; s->volume = 1.0f; s->pcm.fd = -1; s->pcm.capture = capture;
    int rc = address(desc->desc, &s->pcm.card, &s->pcm.device);
    /* The device can still be closing on the other side of a switch, and its node appears a moment after the card. */
    for (int i = 0; !rc; i++) {
        rc = pcm_open(&s->pcm, attrs->sampleRate, f);
        if (i == 20 || (rc != -EBUSY && rc != -EAGAIN && rc != -ENOENT && rc != -EACCES)) break;
        rc = 0; usleep(25000);
    }
    if (rc) { LOG("create failed: %d\n", rc); free(s); return rc; }
    pthread_mutex_init(&s->lock, NULL);
    __atomic_add_fetch(&a->streams, 1, __ATOMIC_ACQ_REL);
    *out = s;
    return 0;
}
static int destroy(struct stream *s)
{
    if (!s) return -EINVAL;
    drop(s);
    close(s->pcm.fd);
    __atomic_sub_fetch(&s->adapter->streams, 1, __ATOMIC_ACQ_REL);
    pthread_mutex_destroy(&s->lock);
    free(s);
    return 0;
}

#define SET(api, field, fn) (api).field = (__typeof__((api).field))(void *)(fn)
#define SHARED(api) do { \
    SET(api, Start, s_start); SET(api, Stop, s_stop); SET(api, Pause, s_stop); SET(api, Resume, s_start); \
    SET(api, Flush, s_flush); SET(api, TurnStandbyMode, s_stop); \
    SET(api, SetVolume, s_set_volume); SET(api, GetVolume, s_get_volume); SET(api, SetMute, s_set_mute); SET(api, GetMute, s_get_mute); \
    SET(api, GetFrameSize, s_frame_size); SET(api, GetFrameCount, s_frame_count); SET(api, GetFrameBufferSize, s_buffer_size); \
    SET(api, GetSampleAttributes, s_attrs); SET(api, SelectScene, s_scene); SET(api, CheckSceneCapability, s_check_scene); \
    SET(api, IsSupportsPauseAndResume, s_pause_support); } while (0)
/* Every slot is a function: what isn't implemented says so. */
static void fill(void *api, size_t size) { for (size_t i = 0; i < size / sizeof(void *); i++) ((void **)api)[i] = (void *)unsupported; }

static int32_t create_render(struct IAudioAdapterVdi *self, const struct AudioDeviceDescriptorVdi *desc,
    const struct AudioSampleAttributesVdi *attrs, struct IAudioRenderVdi **out)
{
    struct stream *s;
    int rc = out ? create((void *)self, desc, attrs, 0, &s) : -EINVAL;
    if (rc) return rc;
    struct IAudioRenderVdi *r = &s->api.render;
    fill(r, sizeof *r);
    SHARED(*r);
    r->RenderFrame = r_frame; r->GetLatency = r_latency; r->SetVolumeWithRamp = r_ramp; r->IsSupportsDrain = r_drain;
    SET(*r, GetRenderPosition, s_position);
    *out = r;
    return 0;
}
static int32_t create_capture(struct IAudioAdapterVdi *self, const struct AudioDeviceDescriptorVdi *desc,
    const struct AudioSampleAttributesVdi *attrs, struct IAudioCaptureVdi **out)
{
    struct stream *s;
    int rc = out ? create((void *)self, desc, attrs, 1, &s) : -EINVAL;
    if (rc) return rc;
    struct IAudioCaptureVdi *c = &s->api.capture;
    fill(c, sizeof *c);
    SHARED(*c);
    c->CaptureFrame = c_frame;
    SET(*c, GetCapturePosition, s_position);
    *out = c;
    return 0;
}
static int32_t destroy_render(struct IAudioAdapterVdi *self, struct IAudioRenderVdi *r) { (void)self; return destroy((void *)r); }
static int32_t destroy_capture(struct IAudioAdapterVdi *self, struct IAudioCaptureVdi *c) { (void)self; return destroy((void *)c); }

/* ---- The adapter ---- */

static int32_t init_ports(struct IAudioAdapterVdi *self) { (void)self; return 0; }
static int32_t capability(struct IAudioAdapterVdi *self, const struct AudioPortVdi *port, struct AudioPortCapabilityVdi *cap)
{
    (void)self;
    if (!port || !cap) return -EINVAL;
    memset(cap, 0, sizeof *cap);
    cap->formats = calloc(NFORMATS, sizeof *cap->formats);
    cap->subPorts = calloc(1, sizeof *cap->subPorts);
    cap->supportSampleFormats = calloc(NFORMATS, sizeof *cap->supportSampleFormats);
    char *name = strdup("USB sound card");
    if (!cap->formats || !cap->subPorts || !cap->supportSampleFormats || !name) {
        free(cap->formats); free(cap->subPorts); free(cap->supportSampleFormats); free(name);
        memset(cap, 0, sizeof *cap);
        return -ENOMEM;
    }
    cap->deviceId = port->portId; cap->hardwareMode = true;
    cap->formatNum = cap->formatsLen = cap->supportSampleFormatsLen = NFORMATS;
    for (int i = 0; i < NFORMATS; i++) cap->formats[i] = FORMATS[i].vdi;
    cap->supportSampleFormats[0] = AUDIO_VDI_SAMPLE_FORMAT_S16;
    cap->supportSampleFormats[1] = AUDIO_VDI_SAMPLE_FORMAT_S24;
    cap->supportSampleFormats[2] = AUDIO_VDI_SAMPLE_FORMAT_S32;
    cap->sampleRateMasks = AUDIO_VDI_SAMPLE_RATE_MASK_48000;
    cap->channelMasks = AUDIO_VDI_CHANNEL_STEREO; cap->channelCount = 2;
    cap->subPortsLen = 1; cap->subPorts[0].portId = port->portId; cap->subPorts[0].desc = name;
    cap->subPorts[0].mask = PORT_VDI_PASSTHROUGH_LPCM;
    return 0;
}
static int32_t route(struct IAudioAdapterVdi *self, const struct AudioRouteVdi *r, int32_t *handle)
{
    static int32_t next;
    (void)self;
    if (!r) return -EINVAL;
    if (handle) *handle = ++next;
    return 0;
}
static int32_t route_end(struct IAudioAdapterVdi *self, int32_t handle) { (void)self; (void)handle; return 0; }
static int32_t mic_mute(struct IAudioAdapterVdi *self, bool m) { ((struct usb_adapter *)self)->mic_mute = m; return 0; }
static int32_t mic_get_mute(struct IAudioAdapterVdi *self, bool *m)
{ if (!m) return -EINVAL; *m = ((struct usb_adapter *)self)->mic_mute; return 0; }
static int32_t get_extra(struct IAudioAdapterVdi *self, enum AudioExtParamKeyVdi key, const char *condition, char *value, uint32_t len)
{
    (void)self;
    if (value && len) value[0] = 0;
    return key == AUDIO_VDI_EXT_PARAM_KEY_USB_DEVICE ? usb_audio_query(condition, value, len) : -ENOTSUP;
}

int usb_audio_load(struct IAudioAdapterVdi **out)
{
    struct usb_adapter *a = calloc(1, sizeof *a);
    if (!a) return -ENOMEM;
    fill(&a->api, sizeof a->api);
    a->api.InitAllPorts = init_ports; a->api.GetPortCapability = capability;
    a->api.CreateRender = create_render; a->api.DestroyRender = destroy_render;
    a->api.CreateCapture = create_capture; a->api.DestroyCapture = destroy_capture;
    a->api.UpdateAudioRoute = route; a->api.ReleaseAudioRoute = route_end;
    a->api.SetMicMute = mic_mute; a->api.GetMicMute = mic_get_mute; a->api.GetExtraParams = get_extra;
    *out = &a->api;
    LOG("adapter loaded\n");
    return 0;
}
int usb_audio_unload(struct IAudioAdapterVdi *adapter)
{
    if (!adapter || adapter->CreateRender != create_render) return -ENOENT;
    if (__atomic_load_n(&((struct usb_adapter *)adapter)->streams, __ATOMIC_ACQUIRE)) return -EBUSY;
    free(adapter);
    LOG("adapter unloaded\n");
    return 0;
}
int usb_audio_describe(struct AudioAdapterDescriptorVdi *out)
{
    struct AudioPortVdi *ports = calloc(2, sizeof *ports);
    char *name = strdup("usb"), *o = strdup("usb_out"), *i = strdup("usb_in");
    if (!ports || !name || !o || !i) { free(ports); free(name); free(o); free(i); return -ENOMEM; }
    ports[0] = (struct AudioPortVdi){ PORT_VDI_OUT, 0, o };
    ports[1] = (struct AudioPortVdi){ PORT_VDI_IN, 1, i };
    *out = (struct AudioAdapterDescriptorVdi){ name, ports, 2 };
    return 0;
}

int usb_audio_query(const char *q, char *value, uint32_t len)
{
    int card = -1, device = 0, n = 0;
    char path[64];
    if (!q || !value || !len) return -EINVAL;
    value[0] = 0;
    const char *c = strstr(q, "#C");
    if (!c || sscanf(c, "#C%dD%d", &card, &device) < 1 || card < 0) return -ENOTSUP;
    if (!strncmp(q, "need_change_usb_device#", 23) || !strncmp(q, "is_root_hub#", 12)) {
        snprintf(value, len, "false");          /* the CPU plays it: DEVICE_TYPE_USB_ARM_HEADSET, this adapter */
    } else if (!strncmp(q, "get_usb_status#", 15)) {
        snprintf(path, sizeof path, "/proc/asound/card%d", card);
        snprintf(value, len, "status=%d", !access(path, F_OK));
    } else if (!strncmp(q, "get_usb_info#", 13)) {
        for (int capture = 0; capture < 2; capture++) {
            unsigned rate = 48000;
            int f = 0, fd = -1, rc = 0;
            /* The nodes get their owner a moment after the card appears. */
            for (int i = 0; i < 20 && (fd = open_node(card, device, capture)) < 0 && (fd == -EACCES || fd == -EBUSY || fd == -EAGAIN); i++) usleep(25000);
            if (fd == -ENOENT) continue;
            rc = fd < 0 ? fd : choose(fd, &rate, &f);
            if (fd >= 0) close(fd);
            if (rc) LOG("card %d %s: can't ask (%d), taken as 48 kHz, 16 bits\n", card, capture ? "capture" : "playback", rc);
            const char *side = capture ? "source" : "sink";
            n += snprintf(value + n, (size_t)n < len ? len - (size_t)n : 0, "%s_rate:%u;%s_format:%s;%s_mmap:0;", side, rate, side,
                FORMATS[f].name, side);
        }
        if ((uint32_t)n >= len) return -ENOSPC;
    } else {
        return -ENOTSUP;
    }
    LOG("query %s: %s\n", q, value);
    return 0;
}
