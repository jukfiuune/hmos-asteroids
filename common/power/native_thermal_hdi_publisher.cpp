/* asteroids: registers the donor's unmodified thermal HDI (libthermal_interface_service_1.1, hosted on the phone by
 * power_host, which we don't start) as thermal_interface_service, with its Binder stub from libthermal_driver. The
 * thermal service (SA 3303, in powermgr) gets the temperatures through it. The implementation reads
 * /vendor/etc/thermal_config/thermal_hdi_config.xml (or the config-policy copy, which prep.d/30-configs.sh binds
 * to the same file), made by device/asteroids/thermal/make-thermal-config.py: the real kernel zones, no simulated
 * sensors. Its constructor parses the config and starts the 5 s poll. Built as the power publisher is.
 * "native_thermal_hdi_publisher --serve" (the asteroids_thermal_hdi service) logs to
 * /data/local/tmp/asteroids-thermal-hdi.txt.
 */
#include "thermal/v1_1/ithermal_interface.h"
#include "object_collector.h"
#include "iservmgr_hdi.h"
#include "hdf_remote_service.h"
#include "hdf_device_class.h"
#include "message_parcel.h"
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
namespace P = OHOS::HDI::Thermal::V1_1;
static volatile sig_atomic_t stop;
static void finish(int) { stop = 1; }
#define LOAD(var, name) do { *reinterpret_cast<void **>(&(var)) = dlsym(driver, name); \
    if (!(var)) { printf("THERMAL_HDI_SYMBOL_MISSING=%s\n", name); return 3; } } while (0)
int main(int argc, char **argv)
{
    setbuf(stdout, nullptr);
    bool serve = argc == 2 && !strcmp(argv[1], "--serve");
    if (argc > 1 && !serve) return 1;
    if (serve) {
        int fd = open("/data/local/tmp/asteroids-thermal-hdi.txt", O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0 || dup2(fd, 1) < 0 || dup2(fd, 2) < 0) return 2;
        if (fd > 2) close(fd);
    }
    signal(SIGTERM, finish); signal(SIGINT, finish); signal(SIGALRM, finish);
    if (!serve) alarm(25);
    auto registryCheck = OHOS::HDI::ServiceManager::V1_0::IServiceManager::Get();
    if (!registryCheck) return 2;
    if (registryCheck->GetService("thermal_interface_service")) {
        puts("THERMAL_HDI_ALREADY_REGISTERED=1"); return 2;
    }
    // The driver library carries the Binder stubs (registered with the object collector when it loads).
    void *driver = dlopen("/vendor/lib64/libthermal_driver.z.so", RTLD_NOW | RTLD_GLOBAL);
    void *factory = dlopen("/vendor/lib64/libthermal_interface_service_1.1.z.so", RTLD_NOW | RTLD_GLOBAL);
    if (!driver || !factory) { printf("THERMAL_HDI_LOAD_ERROR=%s\n", dlerror()); return 3; }
    auto create = reinterpret_cast<P::IThermalInterface *(*)()>(dlsym(factory, "ThermalInterfaceImplGetInstance"));
    if (!create) return 3;
    OHOS::sptr<P::IThermalInterface> implementation = create();
    if (!implementation) return 4;
    auto stub = OHOS::HDI::ObjectCollector::GetInstance().GetOrNewObject(implementation,
        P::IThermalInterface::GetDescriptor());
    if (!stub) { puts("THERMAL_HDI_ORIGINAL_STUB_NULL"); return 5; }
    HdfRemoteService *(*getRemote)(int32_t);
    bool (*setDesc)(HdfRemoteService *, const char *);
    bool (*writeToken)(HdfRemoteService *, HdfSBuf *);
    HdfSBuf *(*obtain)(HdfSbufType); void (*recycle)(HdfSBuf *);
    bool (*str)(HdfSBuf *, const char *); bool (*u16)(HdfSBuf *, uint16_t); bool (*u32)(HdfSBuf *, uint32_t);
    int32_t (*toParcel)(HdfSBuf *, OHOS::MessageParcel **);
    LOAD(getRemote, "HdfRemoteServiceGet"); LOAD(setDesc, "HdfRemoteServiceSetInterfaceDesc");
    LOAD(writeToken, "HdfRemoteServiceWriteInterfaceToken"); LOAD(obtain, "HdfSbufTypedObtain");
    LOAD(recycle, "HdfSbufRecycle"); LOAD(str, "HdfSbufWriteString");
    LOAD(u16, "HdfSbufWriteUint16"); LOAD(u32, "HdfSbufWriteUint32"); LOAD(toParcel, "SbufToParcel");
    auto registry = getRemote(5100);
    if (!registry || !setDesc(registry, "HDI.IServiceManager.V1_0")) return 6;
    auto data = obtain(SBUF_IPC), reply = obtain(SBUF_IPC);
    if (!data || !reply) return 6;
    OHOS::MessageParcel *parcel = nullptr;
    bool valid = writeToken(registry, data) && str(data, "thermal_interface_service") &&
        u16(data, DEVICE_CLASS_DEFAULT) && u32(data, 0) && toParcel(data, &parcel) == 0 &&
        parcel->WriteRemoteObject(stub) && str(data, "") && str(data, "ohos.hdi.thermal.v1_1.IThermalInterface");
    int rc = valid ? registry->dispatcher->Dispatch(registry, 1, data, reply) : -1;
    recycle(data); recycle(reply);
    printf("THERMAL_HDI_PUBLISH_RC=%d uid=%d pid=%d\n", rc, getuid(), getpid());
    if (rc) return 7;
    while (!stop) sleep(1);
    data = obtain(SBUF_IPC); reply = obtain(SBUF_IPC);
    if (data && reply && writeToken(registry, data) && str(data, "thermal_interface_service"))
        printf("THERMAL_HDI_UNPUBLISH_RC=%d\n", registry->dispatcher->Dispatch(registry, 8, data, reply));
    _exit(0);
}
