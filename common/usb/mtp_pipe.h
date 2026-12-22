/* MTP containers over a FunctionFS interface's three endpoints: what the kernel's f_mtp (or OpenHarmony's f_generic) does
 * below OpenHarmony's MTP HDI, for a kernel with neither. The endpoints come from usbguard. Used by the USB HDI
 * (usb_hdi_publisher.cpp) and by the tests (common/usb/test). docs/usb.md.
 *
 * It also is the lock-screen gate: neither the media library's MTP server nor usb_service looks at the screen lock, so
 * every command container is checked here before the server sees it. While locked, only opening and closing a session
 * and GetDeviceInfo pass; anything else is answered Access_Denied, and events are dropped. A transfer that started
 * before the phone was locked finishes. */
#ifndef ASTEROIDS_MTP_PIPE_H
#define ASTEROIDS_MTP_PIPE_H
#include <atomic>
#include <cstdint>
#include <linux/aio_abi.h>
#include <pthread.h>
#include <vector>

class MtpPipe {
public:
    /* The codes the donor's MTP server tells apart (hdf_base.h; mtp_operation_utils.cpp's RECEVIE_OBJECT_*). */
    enum { OK = 0, FAIL = -1, TIMEOUT = -7, IO = -17, CANCELLED = -20, NO_DEVICE = -202 };
    struct Hooks {
        bool (*locked)();                   /* true when in doubt */
        void (*idle)();                     /* a cancelled transfer is cleaned up */
        void (*log)(const char *line);
    };
    explicit MtpPipe(const Hooks &hooks);
    void Open(int in, int out, int intr);   /* takes the descriptors over */
    void Close();                           /* waits for the running calls to end */
    void Enable(bool on);                   /* the PC configured the interface, or left */
    void Cancel();                          /* the PC cancelled the running transaction, or reset the interface */
    void Start();
    void Stop();                            /* ends the running calls; later ones fail until Start */

    int Read(std::vector<uint8_t> &data);   /* one command, or a data phase (its first part for SendObject) */
    int Write(const uint8_t *data, size_t n);
    int ReceiveFile(int fd, int64_t offset, int64_t length);
    int SendFile(int fd, int64_t offset, int64_t length, uint16_t code, uint32_t transaction);
    int SendEvent(const uint8_t *data, size_t n);

private:
    static constexpr int RING = 4;
    static constexpr size_t CHUNK = 64 * 1024;
    struct Req { struct iocb cb; uint8_t *buf; long res; bool busy, done; };
    struct Aio { aio_context_t ctx; int event; Req req[RING]; };
    struct Container { bool open; bool unknown; int64_t left; };    /* a container partly on the wire */
    struct Lock;

    int Usable(bool wait);
    bool Submit(Aio &a, int i, int fd, bool in, size_t n);
    long Wait(Aio &a, int i, int ms, bool any);
    void Reap(Aio &a, bool block);
    void Abort(Aio &a);
    int Error(long res);
    int Clean();                    /* after an abort: CANCELLED, NO_DEVICE */
    long Get(uint8_t *to, size_t n);
    int Put(size_t n);              /* sends out_.req[0].buf */
    int Header(std::vector<uint8_t> &data);
    int Drain();
    int Deny(uint16_t code, uint32_t transaction);
    int Respond(uint16_t code, uint32_t transaction);
    size_t Round(int64_t n) const { return static_cast<size_t>((n + packet_ - 1) / packet_ * packet_); }
    void Log(const char *f, ...) __attribute__((format(printf, 2, 3)));

    Hooks hooks_;
    pthread_mutex_t bulk_, event_;
    Aio aio_, evAio_;
    int in_ = -1, out_ = -1, intr_ = -1, wake_ = -1;
    size_t packet_ = 512;
    Container rx_ {};
    std::vector<uint8_t> pushed_;   /* a container read too early */
    uint16_t op_ = 0;               /* the running operation */
    int64_t txLeft_ = 0, txTotal_ = 0;
    size_t staged_ = 0;
    std::atomic<bool> open_ {false}, enabled_ {false}, started_ {false}, cancel_ {false}, closing_ {false};
};
#endif
