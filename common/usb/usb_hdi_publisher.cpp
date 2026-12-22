/* asteroids: HarmonyOS's USB HDIs, registered with the HDF service manager under the names and Binder stubs of the
 * donor's usb_host, whose implementations drive Huawei's kernel (its g1 gadget, f_generic.mtp, dual_role_usb) and can't
 * work here:
 *   usb_device_interface_service   IUsbDeviceInterface 2.1: what the phone is to a PC. File transfer (MTP), photo
 *                                  transfer (PTP) or charging; the gadget itself is changed by usbguard only
 *   usb_port_interface_service     IUsbPortInterface 2.0: the Type-C port's roles, read from the kernel's typec class
 *   usbfn_mtp_interface_service    IUsbfnMtpInterface 1.0: the MTP transport under the media library's MTP server
 *                                  (mtp_pipe.cpp), with the lock-screen gate
 * The host side (sticks, keyboards) needs nothing here but a start: usb_service hosts the donor's own host HDI in its
 * process, and like usb_host this loads usb_service (SA 4201) when a PC or a device shows up. Interfaces: OpenHarmony's
 * drivers_interface usb v2_0, v2_1, gadget/mtp/v1_0. docs/usb.md; gaps.md I7.
 *
 * "native_usb_hdi_publisher --serve" (the asteroids_usb_hdi service) logs to /data/local/tmp/asteroids-usb-hdi.txt. */
#include "usb/v2_1/iusb_device_interface.h"
#include "usb/v2_0/iusb_port_interface.h"
#include "usb/gadget/mtp/v1_0/iusbfn_mtp_interface.h"
#include "object_collector.h"
#include "iservmgr_hdi.h"
#include "hdf_remote_service.h"
#include "hdf_device_class.h"
#include "message_parcel.h"
#include "mtp_pipe.h"
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

using namespace OHOS;
namespace V20 = OHOS::HDI::Usb::V2_0;
namespace V21 = OHOS::HDI::Usb::V2_1;
namespace Mtp = OHOS::HDI::Usb::Gadget::Mtp::V1_0;

namespace {
constexpr int USB_SERVICE_SA = 4201;
constexpr int32_t F_HDC = 1 << 2, F_MTP = 1 << 3, F_PTP = 1 << 4, F_STORAGE = 1 << 9;  /* usbd_function.h */
enum { ACT_UPDEVICE = 2, ACT_DOWNDEVICE = 3 };                                        /* usbd_type.h */
constexpr int NOT_INIT = -204;                                                       /* HDF_DEV_ERR_DEV_INIT_FAIL */

void Log(const char *f, ...) __attribute__((format(printf, 1, 2)));
void Log(const char *f, ...)
{
    char b[400];
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    int n = snprintf(b, sizeof b, "%ld.%02ld ", static_cast<long>(t.tv_sec), t.tv_nsec / 10000000);
    va_list ap;
    va_start(ap, f);
    vsnprintf(b + n, sizeof b - static_cast<size_t>(n), f, ap);
    va_end(ap);
    puts(b);
}

struct Lock {
    explicit Lock(pthread_mutex_t &m) : m_(m) { pthread_mutex_lock(&m_); }
    ~Lock() { pthread_mutex_unlock(&m_); }
    pthread_mutex_t &m_;
};

int64_t Now()
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<int64_t>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

/* ---- The lock screen (ScreenLock client library, SA 3704) ---- */

/* An sptr as the library returns it: by hidden pointer, because it has a destructor. The manager is a singleton that is
 * never freed, so the reference is kept. */
struct Ref { void *object; ~Ref() {} };

/* What IsLocked returns when it has answered: the ScreenLock service's own error base plus 0, not 0 (libscreenlock_server:
 * it stores the state, then returns this; seen on the phone 2026-12-22). 0 is accepted too, should a version return it. */
constexpr int32_t E_SCREENLOCK_OK = 0x04a40000;

/* Locked unless the service clearly says otherwise: no library, no service, before the first unlock, any error. */
bool Locked()
{
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    static Ref (*instance)();
    static int32_t (*isLocked)(void *, bool *);
    static bool tried, state = true;
    static int64_t at;
    Lock l(m);
    if (!tried) {
        tried = true;
        void *lib = dlopen("libscreenlock_client.z.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) lib = dlopen("/system/lib64/platformsdk/libscreenlock_client.z.so", RTLD_NOW | RTLD_LOCAL);
        if (lib) {
            *reinterpret_cast<void **>(&instance) = dlsym(lib, "_ZN4OHOS10ScreenLock17ScreenLockManager11GetInstanceEv");
            *reinterpret_cast<void **>(&isLocked) = dlsym(lib, "_ZN4OHOS10ScreenLock17ScreenLockManager8IsLockedERb");
        }
        if (!instance || !isLocked) Log("LOCK STATE UNKNOWN (%s): file transfer stays closed", lib ? "symbols missing" : dlerror());
    }
    if (!instance || !isLocked) return true;
    if (at && Now() - at < 300) return state;
    bool locked = true;
    void *manager = instance().object;
    int32_t rc = manager ? isLocked(manager, &locked) : -1;
    static int32_t last = 0;
    if (rc == E_SCREENLOCK_OK) rc = 0;
    if (rc != last) { Log("lock state query: %d%s", rc, rc ? " (counts as locked)" : ""); last = rc; }
    state = rc != 0 || locked;
    at = Now();
    return state;
}

/* ---- usbguard ---- */

void Idle();
MtpPipe &Pipe()
{
    static MtpPipe pipe({ Locked, Idle, [](const char *line) { Log("mtp: %s", line); } });
    return pipe;
}

pthread_mutex_t g_state = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_answer = PTHREAD_COND_INITIALIZER;
pthread_mutex_t g_set = PTHREAD_MUTEX_INITIALIZER;     /* one change at a time */
int g_guard = -1;
int g_result = 1;                       /* of the running "set": 1 while waiting, 0, or an HDF error */
std::atomic<int32_t> g_functions { F_STORAGE };         /* what usb_service calls charging only */
std::atomic<bool> g_connected { false };

void Tell(const char *cmd) { Lock l(g_state); if (g_guard >= 0) send(g_guard, cmd, strlen(cmd), MSG_NOSIGNAL); }
void Idle() { Tell("idle"); }

int32_t SetFunctions(int32_t want)
{
    const int32_t transfer = want & (F_MTP | F_PTP), other = want & ~(F_MTP | F_PTP | F_STORAGE | F_HDC);
    if (other || transfer == (F_MTP | F_PTP)) {
        Log("FUNCTIONS 0x%x NOT SUPPORTED here (tethering, accessory, serial...; gaps.md I7)", want);
        return HDF_ERR_NOT_SUPPORT;
    }
    if (want & F_HDC) Log("hdc over USB isn't offered (gaps.md I7); the rest of 0x%x is set", want);
    Lock one(g_set);
    const int32_t now = transfer ? transfer : F_STORAGE;
    if (g_functions == now) return HDF_SUCCESS;
    Lock l(g_state);
    if (g_guard < 0) { Log("NO USBGUARD: functions stay 0x%x", g_functions.load()); return HDF_DEV_ERR_NO_DEVICE; }
    const char *cmd = transfer == F_MTP ? "set mtp" : transfer == F_PTP ? "set ptp" : "set debug";
    g_result = 1;
    if (send(g_guard, cmd, strlen(cmd), MSG_NOSIGNAL) < 0) return HDF_ERR_IO;
    struct timespec end;
    clock_gettime(CLOCK_REALTIME, &end);
    end.tv_sec += 25;           /* the guard's worst case: 10 s for the PC, then the way back */
    while (g_result == 1) if (pthread_cond_timedwait(&g_answer, &g_state, &end)) break;
    if (g_result == 1) { Log("usbguard didn't answer \"%s\" in time", cmd); return HDF_ERR_TIMEOUT; }
    if (g_result == 0) g_functions = now;
    Log("functions 0x%x: %d", want, g_result);
    return g_result;
}

/* ---- Subscribers: usb_service. One whose process is gone fails its next event and is dropped. ---- */

struct Subscribers {
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    std::vector<sptr<V20::IUsbdSubscriber>> list;
    template <typename F> void Each(F f)
    {
        std::vector<sptr<V20::IUsbdSubscriber>> copy;
        { Lock l(m); copy = list; }
        for (auto &s : copy) {
            int32_t rc = f(s);
            if (rc == 0) continue;
            Log("subscriber gone (%d)", rc);
            Remove(s);
        }
    }
    void Add(const sptr<V20::IUsbdSubscriber> &s) { Lock l(m); for (auto &x : list) if (x == s) return; if (list.size() < 8) list.push_back(s); }
    void Remove(const sptr<V20::IUsbdSubscriber> &s)
    {
        Lock l(m);
        for (size_t i = 0; i < list.size(); i++) if (list[i] == s) { list.erase(list.begin() + static_cast<long>(i)); return; }
    }
};
Subscribers g_device, g_port;

int32_t Report(const sptr<V20::IUsbdSubscriber> &s, bool connected)
{
    V20::USBDeviceInfo info {};
    info.status = connected ? ACT_UPDEVICE : ACT_DOWNDEVICE;
    return s->DeviceEvent(info);
}

/* ---- The port ---- */

bool ReadFile(const char *path, char *b, size_t n)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t r = fd < 0 ? -1 : read(fd, b, n - 1);
    if (fd >= 0) close(fd);
    b[r > 0 ? r : 0] = 0;
    return r > 0;
}
/* The typec class prints a dual-role port's roles as "host [device]", a single-role one's as "device". */
bool Is(const char *text, const char *role)
{
    char want[24];
    snprintf(want, sizeof want, "[%s]", role);
    return strchr(text, '[') ? strstr(text, want) != nullptr : strncmp(text, role, strlen(role)) == 0;
}
V20::PortInfo PortNow()
{
    V20::PortInfo p {};
    p.portId = 1; p.supportedModes = 3;     /* SUPPORTED_MODES_UFP_DFP */
    char b[64];
    struct stat s;
    if (stat("/sys/class/typec/port0", &s) == 0) {
        if (stat("/sys/class/typec/port0-partner", &s)) return p;       /* nothing plugged in: no roles */
        if (ReadFile("/sys/class/typec/port0/data_role", b, sizeof b)) p.dataRole = Is(b, "host") ? 1 : 2;
        if (ReadFile("/sys/class/typec/port0/power_role", b, sizeof b)) p.powerRole = Is(b, "source") ? 1 : 2;
    } else if (ReadFile("/sys/bus/platform/devices/a600000.ssusb/mode", b, sizeof b)) {
        p.dataRole = !strncmp(b, "host", 4) ? 1 : !strncmp(b, "peripheral", 10) ? 2 : 0;
        p.powerRole = p.dataRole;
    }
    p.mode = p.dataRole == 1 ? 2 : p.dataRole == 2 ? 1 : 0;             /* PORT_MODE_HOST, PORT_MODE_DEVICE */
    return p;
}
void PortCheck()
{
    static V20::PortInfo last {};
    V20::PortInfo p = PortNow();
    if (p.dataRole == last.dataRole && p.powerRole == last.powerRole) return;
    static const char *const D[] = { "nothing", "a device (the phone is the host)", "a host" };
    Log("port: %s attached, %s", D[p.dataRole], p.powerRole == 1 ? "phone gives power" : p.powerRole == 2 ? "phone takes power" : "no power");
    last = p;
    g_port.Each([&](const sptr<V20::IUsbdSubscriber> &s) { return s->PortChangedEvent(p); });
}

/* ---- Loading usb_service, with the class the donor's own HDI uses (it asks samgr for the SA) ---- */

void LoadUsbService(const char *why)
{
    static int32_t (*load)(void *);
    static bool tried;
    alignas(16) static char object[128];
    if (!tried) {
        tried = true;
        void *lib = dlopen("/vendor/lib64/libusb_port_interface_service_2.0.z.so", RTLD_NOW | RTLD_LOCAL);
        void (*make)(void *, int32_t) = nullptr;
        if (lib) {
            *reinterpret_cast<void **>(&make) = dlsym(lib, "_ZN4OHOS3HDI3Usb4V1_215UsbdLoadServiceC1Ei");
            *reinterpret_cast<void **>(&load) = dlsym(lib, "_ZN4OHOS3HDI3Usb4V1_215UsbdLoadService11LoadServiceEv");
        }
        if (make && load) make(object, USB_SERVICE_SA);
        else { load = nullptr; Log("CAN'T LOAD usb_service: %s", lib ? "symbols missing" : dlerror()); }
    }
    if (load) Log("%s: loading usb_service: %d", why, load(object));
}

/* ---- The HDIs ---- */

/* /sys/bus/usb/devices/<dir> of a device by its numbers. */
bool DeviceDir(int bus, int dev, char *out, size_t n)
{
    DIR *d = opendir("/sys/bus/usb/devices");
    struct dirent *e;
    bool hit = false;
    while (d && !hit && (e = readdir(d))) {
        char p[320], b[16];
        if (e->d_name[0] == '.' || strchr(e->d_name, ':')) continue;
        snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/busnum", e->d_name);
        if (!ReadFile(p, b, sizeof b) || atoi(b) != bus) continue;
        snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/devnum", e->d_name);
        if (!ReadFile(p, b, sizeof b) || atoi(b) != dev) continue;
        snprintf(out, n, "%s", e->d_name);
        hit = true;
    }
    if (d) closedir(d);
    return hit;
}
int32_t Authorize(const char *name, bool on)
{
    char p[320];
    snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/authorized", name);
    int fd = open(p, O_WRONLY | O_CLOEXEC);
    bool ok = fd >= 0 && write(fd, on ? "1" : "0", 1) == 1;
    Log("%s %s: %s", on ? "authorize" : "deauthorize", name, ok ? "done" : strerror(errno));
    if (fd >= 0) close(fd);
    return ok ? HDF_SUCCESS : HDF_ERR_IO;
}

class Device : public V21::IUsbDeviceInterface {
public:
    int32_t GetCurrentFunctions(int32_t &funcs) override { funcs = g_functions; return HDF_SUCCESS; }
    int32_t SetCurrentFunctions(int32_t funcs) override { return SetFunctions(funcs); }
    int32_t GetAccessoryInfo(std::vector<std::string> &) override { return HDF_ERR_NOT_SUPPORT; }
    int32_t OpenAccessory(int &fd) override { fd = -1; return HDF_ERR_NOT_SUPPORT; }
    int32_t CloseAccessory(int fd) override { if (fd >= 0) close(fd); return HDF_ERR_NOT_SUPPORT; }
    int32_t BindUsbdDeviceSubscriber(const sptr<V20::IUsbdSubscriber> &s) override
    {
        if (s == nullptr) return HDF_ERR_INVALID_PARAM;
        g_device.Add(s);
        Log("usb_service subscribed (device side), a PC is %s", g_connected ? "there" : "not there");
        /* It is loaded because of the event it has just missed. */
        if (g_connected) Report(s, true);
        return HDF_SUCCESS;
    }
    int32_t UnbindUsbdDeviceSubscriber(const sptr<V20::IUsbdSubscriber> &s) override { g_device.Remove(s); return HDF_SUCCESS; }
    int32_t UsbDeviceAuthorize(uint8_t bus, uint8_t dev, bool on) override
    {
        char name[64];
        return DeviceDir(bus, dev, name, sizeof name) ? Authorize(name, on) : HDF_ERR_INVALID_PARAM;
    }
    int32_t UsbInterfaceAuthorize(const V20::UsbDev &dev, uint8_t config, uint8_t interface, bool on) override
    {
        char name[64], full[96];
        if (!DeviceDir(dev.busNum, dev.devAddr, name, sizeof name)) return HDF_ERR_INVALID_PARAM;
        snprintf(full, sizeof full, "%s:%u.%u", name, config, interface);
        return Authorize(full, on);
    }
    int32_t GetControlTransferData(int32_t, std::vector<uint8_t> &) override { return HDF_ERR_NOT_SUPPORT; }
};

class Port : public V20::IUsbPortInterface {
public:
    /* The roles follow the plug (Type-C firmware over UCSI). Swapping them by hand could turn the port into a host with
     * a PC on it, which cuts the debug link with nothing left to swap it back: refused (gaps.md I7). */
    int32_t SetPortRole(int32_t, int32_t power, int32_t data) override
    {
        V20::PortInfo p = PortNow();
        if (p.powerRole == power && p.dataRole == data) return HDF_SUCCESS;
        Log("PORT ROLE CHANGE REFUSED (power %d, data %d)", power, data);
        return HDF_ERR_NOT_SUPPORT;
    }
    int32_t QueryPort(int32_t &id, int32_t &power, int32_t &data, int32_t &mode) override
    {
        V20::PortInfo p = PortNow();
        id = p.portId; power = p.powerRole; data = p.dataRole; mode = p.mode;
        return HDF_SUCCESS;
    }
    int32_t QueryPorts(std::vector<V20::UsbPort> &list) override
    {
        V20::PortInfo p = PortNow();
        V20::UsbPort u {};
        u.id = p.portId; u.supportedModes = p.supportedModes;
        u.usbPortStatus.currentMode = p.mode;
        u.usbPortStatus.currentPowerRole = p.powerRole;
        u.usbPortStatus.currentDataRole = p.dataRole;
        list.push_back(u);
        return HDF_SUCCESS;
    }
    int32_t BindUsbdPortSubscriber(const sptr<V20::IUsbdSubscriber> &s) override
    {
        if (s == nullptr) return HDF_ERR_INVALID_PARAM;
        g_port.Add(s);
        return HDF_SUCCESS;
    }
    int32_t UnbindUsbdPortSubscriber(const sptr<V20::IUsbdSubscriber> &s) override { g_port.Remove(s); return HDF_SUCCESS; }
};

class MtpFunction : public Mtp::IUsbfnMtpInterface {
public:
    int32_t Start() override
    {
        if (!(g_functions & (F_MTP | F_PTP))) { Log("mtp: Start without file transfer chosen, refused"); return NOT_INIT; }
        Log("mtp: the media library's server is on");
        Pipe().Start();
        return HDF_SUCCESS;
    }
    int32_t Stop() override { Log("mtp: the server stopped"); Pipe().Stop(); return HDF_SUCCESS; }
    int32_t Read(std::vector<uint8_t> &data) override { data.clear(); return Pipe().Read(data); }
    int32_t Write(const std::vector<uint8_t> &data) override { return Pipe().Write(data.data(), data.size()); }
    int32_t ReceiveFile(const Mtp::UsbFnMtpFileSlice &f) override
    {
        int rc = Pipe().ReceiveFile(f.fd, f.offset, f.length);
        close(f.fd);        /* the caller's descriptor, duplicated by Binder */
        return rc;
    }
    int32_t SendFile(const Mtp::UsbFnMtpFileSlice &f) override
    {
        int rc = Pipe().SendFile(f.fd, f.offset, f.length, f.command, f.transactionId);
        close(f.fd);
        return rc;
    }
    int32_t SendEvent(const std::vector<uint8_t> &data) override { return Pipe().SendEvent(data.data(), data.size()); }
    int32_t Init() override { return HDF_SUCCESS; }
    int32_t Release() override { return HDF_SUCCESS; }
};

/* ---- Registration (as power/native_power_hdi_publisher.cpp) ---- */

struct Registry {
    HdfRemoteService *(*getRemote)(int32_t);
    bool (*setDesc)(HdfRemoteService *, const char *);
    bool (*writeToken)(HdfRemoteService *, HdfSBuf *);
    HdfSBuf *(*obtain)(HdfSbufType);
    void (*recycle)(HdfSBuf *);
    bool (*str)(HdfSBuf *, const char *);
    bool (*u16)(HdfSBuf *, uint16_t);
    bool (*u32)(HdfSBuf *, uint32_t);
    int32_t (*toParcel)(HdfSBuf *, MessageParcel **);
    HdfRemoteService *remote;

    bool Load(void *lib)
    {
#define LOAD(var, name) do { *reinterpret_cast<void **>(&(var)) = dlsym(lib, name); \
        if (!(var)) { Log("SYMBOL MISSING: %s", name); return false; } } while (0)
        LOAD(getRemote, "HdfRemoteServiceGet"); LOAD(setDesc, "HdfRemoteServiceSetInterfaceDesc");
        LOAD(writeToken, "HdfRemoteServiceWriteInterfaceToken"); LOAD(obtain, "HdfSbufTypedObtain");
        LOAD(recycle, "HdfSbufRecycle"); LOAD(str, "HdfSbufWriteString"); LOAD(u16, "HdfSbufWriteUint16");
        LOAD(u32, "HdfSbufWriteUint32"); LOAD(toParcel, "SbufToParcel");
#undef LOAD
        remote = getRemote(5100);
        return remote && setDesc(remote, "HDI.IServiceManager.V1_0");
    }
    /* stub: 1, add; no stub: 8, unregister. */
    int Call(const char *name, const char *desc, const sptr<IRemoteObject> &stub)
    {
        HdfSBuf *data = obtain(SBUF_IPC), *reply = obtain(SBUF_IPC);
        MessageParcel *parcel = nullptr;
        bool ok = data && reply && writeToken(remote, data) && str(data, name);
        if (ok && stub != nullptr)
            ok = u16(data, DEVICE_CLASS_DEFAULT) && u32(data, 0) && toParcel(data, &parcel) == 0 && parcel &&
                parcel->WriteRemoteObject(stub) && str(data, "") && str(data, desc);
        int rc = ok ? remote->dispatcher->Dispatch(remote, stub != nullptr ? 1 : 8, data, reply) : -1;
        if (data) recycle(data);
        if (reply) recycle(reply);
        return rc;
    }
};

struct Service { const char *name, *desc; sptr<IRemoteObject> stub; };

/* ---- Events ---- */

/* A packet from usbguard (usbguard.c, handle()). */
void FromGuard(const char *b, const int *fds)
{
    if (strcmp(b, "enable") && strcmp(b, "disable")) Log("usbguard: %s", b);
    if (!strncmp(b, "usb ", 4)) {
        const bool on = b[4] == '1';
        if (on == g_connected) return;
        g_connected = on;
        if (on) LoadUsbService("PC connected");
        g_device.Each([on](const sptr<V20::IUsbdSubscriber> &s) { return Report(s, on); });
        PortCheck();
    } else if (!strcmp(b, "enable")) {
        Pipe().Enable(true);
    } else if (!strcmp(b, "disable")) {
        Pipe().Enable(false);
    } else if (!strcmp(b, "cancel")) {
        Pipe().Cancel();
    } else if (!strcmp(b, "mode debug")) {
        g_functions = F_STORAGE;
        Pipe().Close();
    } else {
        int rc = HDF_SUCCESS;
        if (!strcmp(b, "ok mtp") || !strcmp(b, "ok ptp")) {
            if (fds) Pipe().Open(fds[0], fds[1], fds[2]); else rc = HDF_ERR_BAD_FD;
        } else if (!strcmp(b, "ok debug")) {
            Pipe().Close();
        } else if (!strncmp(b, "err", 3)) {
            rc = HDF_FAILURE;
        } else {
            return;
        }
        Lock l(g_state);
        if (g_result == 1) { g_result = rc; pthread_cond_broadcast(&g_answer); }
    }
}
int GuardConnect()
{
    static const char NAME[] = "asteroids-usbguard";
    struct sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    memcpy(a.sun_path + 1, NAME, sizeof NAME - 1);
    int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    char b[32] = "";
    struct timeval t = { 5, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
    if (connect(s, reinterpret_cast<struct sockaddr *>(&a), static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + sizeof NAME)) ||
        send(s, "lease", 5, MSG_NOSIGNAL) != 5 || recv(s, b, sizeof b - 1, 0) <= 0 || strcmp(b, "ok")) {
        close(s);
        return -1;
    }
    return s;
}
void GuardLost()
{
    Log("USBGUARD GONE: file transfer off, looking for it again");
    {
        Lock l(g_state);
        close(g_guard);
        g_guard = -1;
        if (g_result == 1) { g_result = HDF_DEV_ERR_NO_DEVICE; pthread_cond_broadcast(&g_answer); }
    }
    g_functions = F_STORAGE;
    Pipe().Close();
}
void GuardRead()
{
    char b[256];
    union { char c[CMSG_SPACE(3 * sizeof(int))]; struct cmsghdr h; } u;
    struct iovec io = { b, sizeof b - 1 };
    struct msghdr m = {};
    m.msg_iov = &io; m.msg_iovlen = 1; m.msg_control = u.c; m.msg_controllen = sizeof u.c;
    ssize_t n = recvmsg(g_guard, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0) { GuardLost(); return; }
    b[n] = 0;
    int fds[3];
    struct cmsghdr *h = CMSG_FIRSTHDR(&m);
    bool got = h && h->cmsg_type == SCM_RIGHTS && h->cmsg_len == CMSG_LEN(sizeof fds);
    if (got) memcpy(fds, CMSG_DATA(h), sizeof fds);
    FromGuard(b, got ? fds : nullptr);
}

/* Kernel events: devices on the port while the phone is the host, and role changes. */
void Uevent(char *b, ssize_t n)
{
    const char *action = "", *subsystem = "", *type = "", *path = "";
    b[n] = 0;
    for (char *p = b; p < b + n; p += strlen(p) + 1) {
        if (!strncmp(p, "ACTION=", 7)) action = p + 7;
        else if (!strncmp(p, "SUBSYSTEM=", 10)) subsystem = p + 10;
        else if (!strncmp(p, "DEVTYPE=", 8)) type = p + 8;
        else if (!strncmp(p, "DEVPATH=", 8)) path = p + 8;
    }
    const char *leaf = strrchr(path, '/');
    if (!strcmp(subsystem, "usb") && !strcmp(type, "usb_device") && leaf && strncmp(leaf, "/usb", 4)) {     /* not a root hub */
        if (!strcmp(action, "add")) { Log("USB device added: %s", path); LoadUsbService("device added"); }
        if (!strcmp(action, "remove")) Log("USB device removed: %s", path);
    }
    if (!strcmp(subsystem, "typec") || !strcmp(subsystem, "usb_role")) PortCheck();
}
void DevicesAlreadyThere()
{
    DIR *d = opendir("/sys/bus/usb/devices");
    struct dirent *e;
    while (d && (e = readdir(d)))
        if (e->d_name[0] != '.' && strncmp(e->d_name, "usb", 3) && !strchr(e->d_name, ':')) { LoadUsbService("device already there"); break; }
    if (d) closedir(d);
}

volatile sig_atomic_t g_stop;
void Finish(int) { g_stop = 1; }
}

int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc != 2 || strcmp(argv[1], "--serve")) { puts("native_usb_hdi_publisher --serve"); return 1; }
    int log = open("/data/local/tmp/asteroids-usb-hdi.txt", O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW);
    if (log < 0 || dup2(log, 1) < 0 || dup2(log, 2) < 0) return 2;
    if (log > 2) close(log);
    signal(SIGTERM, Finish); signal(SIGINT, Finish); signal(SIGPIPE, SIG_IGN);

    auto manager = HDI::ServiceManager::V1_0::IServiceManager::Get();
    if (manager == nullptr) { Log("NO HDF SERVICE MANAGER"); return 2; }
    if (manager->GetService("usb_device_interface_service") != nullptr) { Log("ALREADY REGISTERED by another process"); return 2; }
    /* The donor's Binder stubs, which register with the object collector when loaded, and the HDF IPC functions. */
    for (const char *lib : { "libusb_stub_2.0.z.so", "libusb_stub_2.1.z.so", "libusbfn_mtp_stub_1.0.z.so" }) {
        char p[96];
        snprintf(p, sizeof p, "/vendor/lib64/%s", lib);
        if (!dlopen(p, RTLD_NOW | RTLD_GLOBAL)) { Log("LOAD ERROR %s", dlerror()); return 3; }
    }
    void *ipc = dlopen("libhdf_ipc_adapter.z.so", RTLD_NOW | RTLD_GLOBAL);
    static Registry registry;
    if (!ipc || !registry.Load(ipc)) { Log("NO HDF IPC (%s)", ipc ? "symbols" : dlerror()); return 3; }

    /* The gate and the usual state are ready before anyone can call. */
    (void)Pipe();
    auto &collector = HDI::ObjectCollector::GetInstance();
    sptr<V21::IUsbDeviceInterface> device = new Device();
    sptr<V20::IUsbPortInterface> port = new Port();
    sptr<Mtp::IUsbfnMtpInterface> mtp = new MtpFunction();
    Service services[] = {
        { "usb_device_interface_service", "ohos.hdi.usb.v2_1.IUsbDeviceInterface",
          collector.GetOrNewObject(device, V21::IUsbDeviceInterface::GetDescriptor()) },
        { "usb_port_interface_service", "ohos.hdi.usb.v2_0.IUsbPortInterface",
          collector.GetOrNewObject(port, V20::IUsbPortInterface::GetDescriptor()) },
        { "usbfn_mtp_interface_service", "ohos.hdi.usb.gadget.mtp.v1_0.IUsbfnMtpInterface",
          collector.GetOrNewObject(mtp, Mtp::IUsbfnMtpInterface::GetDescriptor()) },
    };
    for (Service &s : services) {
        if (s.stub == nullptr) { Log("NO STUB for %s", s.name); return 5; }
        int rc = registry.Call(s.name, s.desc, s.stub);
        Log("registered %s: %d (uid %d, pid %d)", s.name, rc, getuid(), getpid());
        if (rc) return 7;
    }

    struct { sa_family_t family; unsigned short pad; uint32_t pid, groups; } na = { AF_NETLINK, 0, 0, 1 };
    int nl = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 15 /* NETLINK_KOBJECT_UEVENT */);
    if (nl < 0 || bind(nl, reinterpret_cast<struct sockaddr *>(&na), sizeof na)) Log("NO KERNEL EVENTS: %s", strerror(errno));
    PortCheck();
    DevicesAlreadyThere();
    bool complained = false;
    while (!g_stop) {
        if (g_guard < 0) {
            int s = GuardConnect();
            if (s >= 0) { Log("connected to usbguard"); Lock l(g_state); g_guard = s; complained = false; }
            else if (!complained) { Log("NO USBGUARD (%s): file transfer can't be offered; trying again", strerror(errno)); complained = true; }
        }
        struct pollfd p[2] = { { nl, POLLIN, 0 }, { g_guard, POLLIN, 0 } };
        poll(p, 2, g_guard < 0 ? 3000 : -1);
        if (p[0].revents) {
            static char b[8193];
            ssize_t n;
            while ((n = recv(nl, b, sizeof b - 1, 0)) > 0) Uevent(b, n);
        }
        if (p[1].revents) GuardRead();
    }
    for (Service &s : services) Log("unregistered %s: %d", s.name, registry.Call(s.name, s.desc, nullptr));
    _exit(0);       /* closes the guard's lease: back to debug only */
}
