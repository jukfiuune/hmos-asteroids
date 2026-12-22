/* Test of common/usb/audio_usb_vdi.c (run.sh, scenario "audio"): the adapter's calls as audio_server makes them.
 *   audiotest play <card> <seconds>     info, open, play a 440 Hz tone, position, mute, close
 *   audiotest loop <card>               snd-aloop: what is played on device 0 is captured from device 1
 *   audiotest pull <card> <sysfs authorized file>   the card goes away while playing */
#include "audio_usb_vdi.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int bad;
static void t(const char *what, int ok) { printf("%s: audio: %s\n", ok ? "PASS" : "FAIL", what); bad |= !ok; }
static double now(void) { struct timespec x; clock_gettime(CLOCK_MONOTONIC, &x); return x.tv_sec + x.tv_nsec / 1e9; }
static struct IAudioAdapterVdi *a;
static char desc[64];
static struct AudioSampleAttributesVdi attrs(int ch)
{
    struct AudioSampleAttributesVdi s = { .interleaved = true, .format = AUDIO_VDI_FORMAT_TYPE_PCM_16_BIT, .sampleRate = 48000,
        .channelCount = (unsigned)ch };
    return s;
}
static struct IAudioRenderVdi *render(int card, int device)
{
    struct IAudioRenderVdi *r = 0;
    struct AudioSampleAttributesVdi s = attrs(2);
    snprintf(desc, sizeof desc, "card=%d;device=%d", card, device);
    struct AudioDeviceDescriptorVdi d = { 0, PIN_VDI_OUT_USB_HEADSET, desc };
    t("open for playback", a->CreateRender(a, &d, &s, &r) == 0 && r);
    if (!r) exit(1);
    return r;
}
static int16_t buf[960 * 2];
static void tone(int n) { for (int i = 0; i < 960; i++) buf[2 * i] = buf[2 * i + 1] = (int16_t)(12000 * sin(2 * M_PI * 440 * (n * 960 + i) / 48000)); }
static volatile int playing = 1;
static void *player(void *r_)
{
    struct IAudioRenderVdi *r = r_;
    uint64_t done;
    for (int i = 0; playing; i++) { tone(i); if (r->RenderFrame(r, (int8_t *)buf, sizeof buf, &done)) break; }
    return 0;
}
static double level(struct IAudioCaptureVdi *c, int chunks)
{
    static int16_t in[960 * 2];
    double sum = 0;
    for (int i = 0; i < chunks; i++) {
        uint32_t len = sizeof in; uint64_t done;
        if (c->CaptureFrame(c, (int8_t *)in, &len, &done) || done != sizeof in) return -1;
        for (int k = 0; k < 960 * 2; k++) sum += (double)in[k] * in[k];
    }
    return sqrt(sum / chunks / 960 / 2);
}
int main(int argc, char **v)
{
    if (argc < 3) return 2;
    int card = atoi(v[2]);
    char q[64], value[256];
    t("adapter loads", usb_audio_load(&a) == 0 && a->InitAllPorts(a) == 0);
    snprintf(q, sizeof q, "need_change_usb_device#C%dD0", card);
    t("not the DSP path", usb_audio_query(q, value, sizeof value) == 0 && !strcmp(value, "false"));
    snprintf(q, sizeof q, "get_usb_info#C%dD0", card);
    t("asks the card", usb_audio_query(q, value, sizeof value) == 0 && strstr(value, "sink_rate:48000;sink_format:AUDIO_FORMAT_PCM_16_BIT;"));
    printf("info: %s\n", value);
    if (!strcmp(v[1], "play")) {
        struct IAudioRenderVdi *r = render(card, 0);
        uint64_t done, pos; struct AudioTimeStampVdi ts;
        int n = atoi(v[3]) * 50, rc = r->Start(r);
        double t0 = now();
        for (int i = 0; i < n && !rc; i++) { tone(i); rc = r->RenderFrame(r, (int8_t *)buf, sizeof buf, &done); }
        double dt = now() - t0;
        printf("%d x 20 ms in %.2f s, rc %d\n", n, dt, rc);
        t("plays in real time", !rc && dt > n / 50.0 * 0.8 && dt < n / 50.0 * 1.3);
        t("position", r->GetRenderPosition(r, &pos, &ts) == 0 && pos > 0 && pos <= (uint64_t)n * 960);
        t("flush, stop", r->Flush(r) == 0 && r->Stop(r) == 0);
        t("busy adapter stays", usb_audio_unload(a) == -16);
        t("close", a->DestroyRender(a, r) == 0);
    } else if (!strcmp(v[1], "loop")) {
        struct IAudioRenderVdi *r = render(card, 0);
        struct IAudioCaptureVdi *c = 0;
        struct AudioSampleAttributesVdi s = attrs(2);
        snprintf(desc, sizeof desc, "card=%d;device=1", card);
        struct AudioDeviceDescriptorVdi d = { 0, PIN_VDI_IN_USB_HEADSET, desc };
        t("open for capture", a->CreateCapture(a, &d, &s, &c) == 0 && c);
        pthread_t p;
        r->Start(r); pthread_create(&p, 0, player, r);
        t("capture starts", c->Start(c) == 0);
        level(c, 25);
        double l = level(c, 25);
        printf("level %.0f (8485 played)\n", l);
        t("the tone comes back", l > 8300 && l < 8700);
        r->SetVolume(r, 0.5f); level(c, 25); l = level(c, 25);
        t("volume", l > 4100 && l < 4400);
        r->SetMute(r, true); level(c, 25); t("mute", level(c, 25) == 0);
        r->SetMute(r, false); a->SetMicMute(a, true); level(c, 5); t("microphone mute", level(c, 10) == 0);
        playing = 0; pthread_join(p, 0);
        a->DestroyCapture(a, c); a->DestroyRender(a, r);
    } else {
        struct IAudioRenderVdi *r = render(card, 0);
        uint64_t done; int rc = r->Start(r); double t0 = now();
        for (int i = 0; now() - t0 < 5 && !rc; i++) {
            if (i == 25) { FILE *f = fopen(v[3], "w"); if (f) { fputs("0", f); fclose(f); } }
            tone(i); rc = r->RenderFrame(r, (int8_t *)buf, sizeof buf, &done);
        }
        printf("pulled: rc %d after %.2f s\n", rc, now() - t0);
        t("a pulled card is an error, not a hang", rc != 0 && now() - t0 < 4);
        t("stop and close after that", r->Stop(r) == 0 && a->DestroyRender(a, r) == 0);
    }
    t("adapter unloads", usb_audio_unload(a) == 0);
    return bad;
}
