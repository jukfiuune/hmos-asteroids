#include "sensor_interface_service.h"
#include "ssc_backend.h"
#include "ssc_time.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <hilog/log.h>
#include <iproxy_broker.h>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <time.h>
#include <vector>

extern "C" int SetParameter(const char *key, const char *value);

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0xD002515
#define LOG_TAG "asteroids_sensor_hdi"

namespace OHOS::HDI::Sensor::V3_1 {
using namespace V3_0;

namespace {
constexpr uint64_t LEGACY_CLIENT = UINT64_MAX;
constexpr int64_t DEFAULT_INTERVAL_NS = 20000000;
constexpr int32_t LOCAL_DEVICE = -1;
// asteroids: the declared sensor list (asteroids-sensors.list): served at once, checked against SSC once it is up.
constexpr char DECLARED_LIST[] = "/vendor/etc/asteroids/sensors.list";
constexpr char DECLARED_PARAMETER[] = "asteroids.sensors.declared";

struct Declared {
    uint32_t kind = 0;
    std::string name;
    std::string vendor;
    std::string firmware;  // empty: not declared
    float maxRange = 0;
    float accuracy = -1;  // negative: not declared
    int64_t minDelay = 0;
    int64_t maxDelay = 0;
};

std::vector<Declared> LoadDeclared()
{
    std::vector<Declared> list;
    FILE *file = std::fopen(DECLARED_LIST, "re");
    if (file == nullptr) {
        HILOG_ERROR(LOG_CORE, "no declared sensor list %{public}s: the list waits for SSC", DECLARED_LIST);
        return list;
    }
    char line[256];
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        if (line[0] == '#' || line[0] == '\n') continue;
        unsigned kind = 0;
        char name[64], vendor[64], firmware[64], accuracy[32];
        float range = 0;
        long long minDelay = 0, maxDelay = 0;
        if (std::sscanf(line, "%u %63s %63s %63s %f %31s %lld %lld", &kind, name, vendor, firmware, &range, accuracy,
                &minDelay, &maxDelay) != 8 || SscKindType(kind) == nullptr) {
            HILOG_ERROR(LOG_CORE, "declared sensor list: bad line \"%{public}s\"", line);
            continue;
        }
        Declared entry;
        entry.kind = kind;
        entry.name = name;
        entry.vendor = vendor;
        entry.firmware = std::strcmp(firmware, "-") == 0 ? "" : firmware;
        entry.maxRange = range;
        entry.accuracy = std::strcmp(accuracy, "-") == 0 ? -1.0f : std::strtof(accuracy, nullptr);
        entry.minDelay = minDelay;
        entry.maxDelay = maxDelay;
        list.push_back(entry);
    }
    std::fclose(file);
    return list;
}

DeviceSensorInfo Identity(uint32_t kind)
{
    return {LOCAL_DEVICE, static_cast<int32_t>(kind), 0, Location::LOCAL};
}

int32_t Result(int32_t result)
{
    return result == SSC_OK ? HDF_SUCCESS : HDF_FAILURE;
}

// asteroids: every kind the backend knows; those the hub doesn't have (this phone: pressure, hall) fail discovery
// and are left out of the sensor list.
constexpr uint32_t KINDS[] = {SSC_ACCEL, SSC_GYRO, SSC_MAG, SSC_LIGHT, SSC_PRESSURE, SSC_HALL, SSC_PROXIMITY};
}

struct SensorInterfaceService::Impl {
    struct Stream {
        Impl *owner = nullptr;
        uint32_t kind = 0;
        SscBackend *backend = nullptr;
        SscSensorInfo info{};
        std::map<uint64_t, int64_t> intervals;
        std::set<uint64_t> enabled;
        bool discovered = false;
        bool running = false;
        float rate = 0.0f;
        std::atomic<int32_t> lastError{SSC_OK};
    };

    struct Client {
        sptr<ISensorCallback> callback;
        bool asynchronous = true;
        std::set<uint32_t> enabled;
    };

    // 启停锁与回调锁分离，停止线程时不阻塞数据回调
    std::mutex operationMutex;
    std::mutex callbackMutex;
    std::array<Stream, sizeof(KINDS) / sizeof(KINDS[0])> streams;
    std::map<uint64_t, Client> clients;
    SscTime time{};
    bool timeReady = false;
    std::atomic<int64_t> nextTimeRefresh{0};
    std::atomic<bool> stopped{false};
    // asteroids: declared list mode (see LoadDeclared): discovery runs in this thread, never in a caller's.
    std::vector<Declared> declared;
    bool allDiscovered = false;  // under operationMutex
    std::thread discoverer;
    std::mutex wakeMutex;
    std::condition_variable wake;

    Impl()
    {
        timeReady = SscTimeInit(&time) == 0;
        for (size_t index = 0; index < streams.size(); ++index) {
            auto &stream = streams[index];
            stream.owner = this;
            stream.kind = KINDS[index];
            SscBackendCreate(stream.kind, &stream.backend);
        }
        declared = LoadDeclared();
        if (!declared.empty()) {
            SetParameter(DECLARED_PARAMETER, "waiting");
            discoverer = std::thread([this] { DiscoverDeclared(); });
        }
    }

    const Declared *DeclaredFor(uint32_t kind) const
    {
        for (const auto &entry : declared) {
            if (entry.kind == kind) return &entry;
        }
        return nullptr;
    }

    void StopDiscoverer()
    {
        stopped.store(true);
        {
            std::lock_guard<std::mutex> lock(wakeMutex);
            wake.notify_all();
        }
        if (discoverer.joinable()) discoverer.join();
    }

    static int64_t NowMs()
    {
        timespec now{};
        clock_gettime(CLOCK_BOOTTIME, &now);
        return now.tv_sec * INT64_C(1000) + now.tv_nsec / 1000000;
    }

    // Discovers every declared kind (SSC may take seconds to come up after sscrpcd starts; each attempt may wait for
    // its QRTR lookup), outside operationMutex so callers are never held up. Streams enabled meanwhile start as soon
    // as their sensor is discovered. Then compares SSC's description with the declared one.
    void DiscoverDeclared()
    {
        const int64_t start = NowMs();
        unsigned backoff = 500;
        while (!stopped.load()) {
            bool all = true;
            for (auto &stream : streams) {
                if (DeclaredFor(stream.kind) == nullptr) continue;
                {
                    std::lock_guard<std::mutex> lock(operationMutex);
                    if (stream.discovered) continue;
                }
                SscSensorInfo info{};
                int32_t result = stream.backend == nullptr ? SSC_INVALID : SscBackendDiscover(stream.backend, &info);
                std::lock_guard<std::mutex> lock(operationMutex);
                if (stopped.load()) return;
                HdfSensorInformation described{};
                if (result == SSC_OK && info.available && info.type_matches) {
                    stream.info = info;
                    stream.discovered = Describe(stream, described);
                }
                if (!stream.discovered) {
                    all = false;
                    continue;
                }
                if (!stream.enabled.empty() && Apply(stream) != HDF_SUCCESS) {
                    HILOG_ERROR(LOG_CORE, "kind %{public}u: starting the streams enabled before discovery failed",
                        stream.kind);
                }
            }
            if (all) break;
            std::unique_lock<std::mutex> lock(wakeMutex);
            wake.wait_for(lock, std::chrono::milliseconds(backoff), [this] { return stopped.load(); });
            backoff = backoff < 2000 ? backoff * 2 : 2000;
        }
        if (stopped.load()) return;
        std::lock_guard<std::mutex> lock(operationMutex);
        allDiscovered = true;
        unsigned mismatches = 0;
        for (auto &stream : streams) {
            const Declared *entry = DeclaredFor(stream.kind);
            HdfSensorInformation real{};
            if (entry == nullptr || !Describe(stream, real)) continue;
            HILOG_WARN(LOG_CORE, "SSC kind %{public}u: %{public}s %{public}s firmware %{public}s range %{public}f "
                "accuracy %{public}f delay %{public}lld..%{public}lld ns", stream.kind, real.sensorName.c_str(),
                real.vendorName.c_str(), real.firmwareVersion.c_str(), real.maxRange, real.accuracy,
                static_cast<long long>(real.minDelay), static_cast<long long>(real.maxDelay));
            bool same = real.sensorName == entry->name && real.vendorName == entry->vendor &&
                std::fabs(real.maxRange - entry->maxRange) <= 0.001f * std::max(1.0f, entry->maxRange) &&
                real.minDelay == entry->minDelay && real.maxDelay == entry->maxDelay &&
                (entry->firmware.empty() || real.firmwareVersion == entry->firmware) &&
                (entry->accuracy < 0 || std::fabs(real.accuracy - entry->accuracy) <= 1e-6f);
            if (!same) {
                ++mismatches;
                HILOG_ERROR(LOG_CORE, "kind %{public}u differs from the declared list (%{public}s %{public}s range "
                    "%{public}f delay %{public}lld..%{public}lld): the sensor service keeps the declared values until "
                    "the next boot; update asteroids-sensors.list", stream.kind, entry->name.c_str(),
                    entry->vendor.c_str(), entry->maxRange, static_cast<long long>(entry->minDelay),
                    static_cast<long long>(entry->maxDelay));
            }
        }
        HILOG_WARN(LOG_CORE, "declared list checked against SSC after %{public}lld ms: %{public}u differences",
            static_cast<long long>(NowMs() - start), mismatches);
        SetParameter(DECLARED_PARAMETER, mismatches == 0 ? "match" : "mismatch");
    }

    ~Impl()
    {
        StopDiscoverer();
        for (auto &stream : streams) {
            if (stream.backend != nullptr) {
                SscBackendDestroy(stream.backend);
            }
        }
        if (timeReady) {
            SscTimeDestroy(&time);
        }
    }

    Stream *Find(const DeviceSensorInfo &identity)
    {
        if (stopped.load()) {
            return nullptr;
        }
        for (auto &stream : streams) {
            const auto expected = Identity(stream.kind);
            if (identity.deviceId == expected.deviceId && identity.sensorType == expected.sensorType &&
                identity.sensorId == expected.sensorId && identity.location == expected.location) {
                return &stream;
            }
        }
        return nullptr;
    }

    int32_t Discover(Stream &stream)
    {
        if (stopped.load()) {
            return HDF_FAILURE;
        }
        if (stream.discovered) {
            return HDF_SUCCESS;
        }
        if (stream.backend == nullptr || SscBackendDiscover(stream.backend, &stream.info) != SSC_OK) {
            return HDF_FAILURE;
        }
        stream.discovered = stream.info.available && stream.info.type_matches;
        return stream.discovered ? HDF_SUCCESS : HDF_FAILURE;
    }

    // The sensor's description from SSC's; false while its metadata is incomplete (then it is rediscovered).
    bool Describe(Stream &stream, HdfSensorInformation &sensor)
    {
        const auto &native = stream.info;
        // asteroids: on-change sensors (light, proximity) report no rates, and may lack a selected range or
        // resolution: those come from the range list, or default.
        const bool onChange = SscKindOnChange(stream.kind) != 0;
        uint32_t required = onChange ? 0 : SSC_INFO_SELECTED_RANGE | SSC_INFO_SELECTED_RESOLUTION | SSC_INFO_RATES;
        if ((native.present & required) != required || (!onChange && native.rate_count == 0)) {
            // 元数据不完整时允许下一次重新发现
            stream.discovered = false;
            return false;
        }
        sensor.deviceSensorInfo = Identity(stream.kind);
        sensor.sensorName = native.name;
        sensor.vendorName = native.vendor;
        sensor.firmwareVersion = std::to_string(native.version);
        SscRange range = native.selected_range;
        if (!(native.present & SSC_INFO_SELECTED_RANGE) && native.range_count > 0) {
            range = native.ranges[0];
        }
        sensor.maxRange = std::max(std::fabs(range.minimum), std::fabs(range.maximum));
        sensor.accuracy = (native.present & SSC_INFO_SELECTED_RESOLUTION) ? native.selected_resolution : 1.0f;
        // 供体SensorService直接按纳秒接收HDI采样间隔
        if (native.rate_count > 0) {
            auto rates = std::minmax_element(native.rates_hz, native.rates_hz + native.rate_count);
            sensor.minDelay = static_cast<int64_t>(1000000000.0 / *rates.second);
            sensor.maxDelay = static_cast<int64_t>(1000000000.0 / *rates.first);
        } else {
            sensor.minDelay = 0;
            sensor.maxDelay = 1000000000;
        }
        return true;
    }

    static void OnError(const SscBackendError *error, void *context)
    {
        auto &stream = *static_cast<Stream *>(context);
        stream.lastError.store(error->result);
    }

    static void OnSample(const SscRawSample *sample, void *context)
    {
        auto &stream = *static_cast<Stream *>(context);
        auto &owner = *stream.owner;
        timespec now{};
        if (clock_gettime(CLOCK_BOOTTIME, &now) == 0) {
            int64_t current = now.tv_sec * INT64_C(1000000000) + now.tv_nsec;
            int64_t next = owner.nextTimeRefresh.load();
            if (current >= next) {
                if (SscTimeRefresh(&owner.time) != 0) {
                    return;
                }
                owner.nextTimeRefresh.store(current + SSC_TIME_REFRESH_PERIOD_NS);
            }
        }
        int64_t timestamp;
        if (!owner.timeReady || SscTimeConvert(&owner.time, sample->timestamp_ticks, &timestamp) != 0) {
            return;
        }
        HdfSensorEvents event{};
        event.deviceSensorInfo = Identity(stream.kind);
        event.version = 0;
        event.timestamp = timestamp;
        event.mode = 1;
        event.data.resize(sizeof(sample->values));
        // SSC已输出设备坐标系的工厂校准SI数值，不重复旋转或缩放
        std::memcpy(event.data.data(), sample->values, sizeof(sample->values));
        // asteroids: light and proximity carry raw channels after their value (lux; distance in cm, 0 near), which
        // HarmonyOS would read as color temperature and the like: only the value goes up.
        if (stream.kind == SSC_LIGHT || stream.kind == SSC_PROXIMITY) {
            std::memset(event.data.data() + sizeof(float), 0, sizeof(sample->values) - sizeof(float));
        }
        event.dataLen = event.data.size();
        std::vector<Client> recipients;
        {
            std::lock_guard<std::mutex> lock(owner.callbackMutex);
            for (const auto &[id, client] : owner.clients) {
                (void)id;
                if (client.enabled.count(stream.kind)) {
                    recipients.push_back(client);
                }
            }
        }
        // 复用原生HDI回调，不把到达时间冒充采样时间
        for (const auto &client : recipients) {
            if (client.asynchronous) {
                client.callback->OnDataEventAsync({event});
            } else {
                client.callback->OnDataEvent(event);
            }
        }
    }

    int32_t Apply(Stream &stream)
    {
        // asteroids: a declared sensor SSC has not described yet: DiscoverDeclared applies its requests later.
        if (!stream.discovered) {
            return HDF_SUCCESS;
        }
        float rate = 0.0f;
        for (auto id : stream.enabled) {
            auto iterator = stream.intervals.find(id);
            int64_t interval = iterator == stream.intervals.end() ? DEFAULT_INTERVAL_NS : iterator->second;
            rate = std::max(rate, static_cast<float>(1000000000.0 / interval));
        }
        if (stream.running && rate == stream.rate) {
            uint32_t state;
            SscBackendError error{};
            if (SscBackendGetState(stream.backend, &state, &error) == SSC_OK && state == SSC_RUNNING) {
                return HDF_SUCCESS;
            }
        }
        if (stream.running) {
            int32_t stopped = SscBackendStop(stream.backend);
            stream.running = false;
            if (stopped != SSC_OK) {
                return HDF_FAILURE;
            }
        }
        stream.rate = rate;
        if (rate == 0.0f) {
            return HDF_SUCCESS;
        }
        SscBackendConfig config{rate};
        stream.lastError.store(SSC_OK);
        int32_t result = SscBackendStart(stream.backend, &config, OnSample, OnError, &stream);
        stream.running = result == SSC_OK;
        return Result(result);
    }

    int32_t Enable(const DeviceSensorInfo &identity, uint64_t id, bool enabled)
    {
        std::lock_guard<std::mutex> lock(operationMutex);
        auto *stream = Find(identity);
        if (stream == nullptr || !timeReady) {
            return HDF_ERR_INVALID_PARAM;
        }
        // asteroids: with a declared list, a declared sensor may be enabled before SSC has described it (it starts
        // once discovered; never discover here, in the caller's thread); one not declared is not in the list.
        if (!declared.empty() ? DeclaredFor(stream->kind) == nullptr : Discover(*stream) != HDF_SUCCESS) {
            return HDF_ERR_INVALID_PARAM;
        }
        if (!stream->discovered && enabled) {
            HILOG_WARN(LOG_CORE, "kind %{public}u enabled before SSC is up: starts once discovered", stream->kind);
        }
        const auto previous = stream->enabled;
        {
            std::lock_guard<std::mutex> callbacks(callbackMutex);
            auto client = clients.find(id);
            if (client == clients.end()) {
                return HDF_ERR_INVALID_OBJECT;
            }
            if (enabled) {
                client->second.enabled.insert(stream->kind);
            } else {
                client->second.enabled.erase(stream->kind);
            }
        }
        if (enabled) {
            stream->enabled.insert(id);
        } else {
            stream->enabled.erase(id);
        }
        int32_t result = Apply(*stream);
        if (result != HDF_SUCCESS) {
            // 请求变更失败时恢复原订阅，再恢复原采样配置
            stream->enabled = previous;
            {
                std::lock_guard<std::mutex> callbacks(callbackMutex);
                if (previous.count(id)) {
                    clients[id].enabled.insert(stream->kind);
                } else {
                    clients[id].enabled.erase(stream->kind);
                }
            }
            Apply(*stream);
        }
        return result;
    }

    int32_t Batch(const DeviceSensorInfo &identity, uint64_t id, int64_t sampling, int64_t report)
    {
        std::lock_guard<std::mutex> lock(operationMutex);
        auto *stream = Find(identity);
        if (stream == nullptr || sampling <= 0 || report < 0) {
            return HDF_ERR_INVALID_PARAM;
        }
        // 逐帧交付满足最大上报延迟，不额外积压批次
        const auto previous = stream->intervals;
        stream->intervals[id] = sampling;
        int32_t result = stream->enabled.count(id) ? Apply(*stream) : HDF_SUCCESS;
        if (result != HDF_SUCCESS) {
            stream->intervals = previous;
            Apply(*stream);
        }
        return result;
    }

    int32_t Register(int32_t group, const sptr<ISensorCallback> &callback, uint64_t id, bool asynchronous)
    {
        if (group != HDF_TRADITIONAL_SENSOR_TYPE || callback == nullptr) {
            return HDF_ERR_INVALID_PARAM;
        }
        std::lock_guard<std::mutex> lock(operationMutex);
        if (stopped.load()) {
            return HDF_FAILURE;
        }
        std::lock_guard<std::mutex> callbacks(callbackMutex);
        auto &client = clients[id];
        client.callback = callback;
        client.asynchronous = asynchronous;
        return HDF_SUCCESS;
    }

    int32_t Unregister(int32_t group, const sptr<ISensorCallback> &callback, uint64_t id)
    {
        if (group != HDF_TRADITIONAL_SENSOR_TYPE || callback == nullptr) {
            return HDF_ERR_INVALID_PARAM;
        }
        std::lock_guard<std::mutex> lock(operationMutex);
        {
            std::lock_guard<std::mutex> callbacks(callbackMutex);
            auto found = clients.find(id);
            if (found == clients.end()) {
                return HDF_ERR_INVALID_OBJECT;
            }
            if (found->second.callback != callback) {
                if (!found->second.callback->IsProxy() || !callback->IsProxy()) {
                    return HDF_ERR_INVALID_OBJECT;
                }
                // 按底层回调对象识别不同IPC代理的同一订阅
                auto registeredObject = hdi_objcast<ISensorCallback>(found->second.callback);
                auto requestedObject = hdi_objcast<ISensorCallback>(callback);
                if (registeredObject == nullptr || registeredObject != requestedObject) {
                    return HDF_ERR_INVALID_OBJECT;
                }
            }
            clients.erase(found);
        }
        int32_t result = HDF_SUCCESS;
        for (auto &stream : streams) {
            const float previousRate = stream.rate;
            const bool previouslyRunning = stream.running;
            stream.intervals.erase(id);
            if (stream.enabled.erase(id) && Apply(stream) != HDF_SUCCESS) {
                result = HDF_FAILURE;
                if (previouslyRunning && previousRate > 0.0f && !stream.enabled.empty()) {
                    // 降频失败时恢复原物理速率，保留其余订阅
                    SscBackendConfig config{previousRate};
                    stream.lastError.store(SSC_OK);
                    int32_t restored = SscBackendStart(stream.backend, &config, OnSample, OnError, &stream);
                    stream.running = restored == SSC_OK;
                    stream.rate = stream.running ? previousRate : 0.0f;
                    if (restored != SSC_OK) {
                        stream.lastError.store(restored);
                    }
                }
            }
        }
        return result;
    }
};

SensorInterfaceService::SensorInterfaceService() : impl_(std::make_unique<Impl>()) {}
SensorInterfaceService::~SensorInterfaceService() = default;

int32_t SensorInterfaceService::Shutdown()
{
    impl_->StopDiscoverer();  // it takes operationMutex: before ours
    std::lock_guard<std::mutex> lock(impl_->operationMutex);
    impl_->stopped.store(true);
    {
        std::lock_guard<std::mutex> callbacks(impl_->callbackMutex);
        impl_->clients.clear();
    }
    int32_t result = HDF_SUCCESS;
    // 服务退出前先停止全部真实订阅，再释放注册对象
    for (auto &stream : impl_->streams) {
        stream.enabled.clear();
        if (stream.backend != nullptr && SscBackendStop(stream.backend) != SSC_OK) {
            result = HDF_FAILURE;
        }
        stream.running = false;
    }
    return result;
}

int32_t SensorInterfaceService::GetAllSensorInfo(std::vector<HdfSensorInformation> &info)
{
    std::lock_guard<std::mutex> lock(impl_->operationMutex);
    info.clear();
    // asteroids: with a declared list, it is the answer until SSC has described every declared sensor, so the sensor
    // service can start at boot (the display power manager and msdp look for sensors once, early).
    if (!impl_->declared.empty() && !impl_->allDiscovered) {
        for (const auto &entry : impl_->declared) {
            HdfSensorInformation sensor{};
            sensor.deviceSensorInfo = Identity(entry.kind);
            sensor.sensorName = entry.name;
            sensor.vendorName = entry.vendor;
            sensor.firmwareVersion = entry.firmware.empty() ? "0" : entry.firmware;
            sensor.maxRange = entry.maxRange;
            sensor.accuracy = entry.accuracy < 0 ? 1.0f : entry.accuracy;
            sensor.minDelay = entry.minDelay;
            sensor.maxDelay = entry.maxDelay;
            info.push_back(std::move(sensor));
        }
        HILOG_WARN(LOG_CORE, "served the declared sensor list (%{public}zu sensors), SSC not yet up", info.size());
        return HDF_SUCCESS;
    }
    for (auto &stream : impl_->streams) {
        if (!impl_->declared.empty() && impl_->DeclaredFor(stream.kind) == nullptr) {
            continue;
        }
        HdfSensorInformation sensor{};
        if (impl_->Discover(stream) != HDF_SUCCESS || !impl_->Describe(stream, sensor)) {
            continue;
        }
        info.push_back(std::move(sensor));
    }
    return info.empty() ? HDF_FAILURE : HDF_SUCCESS;
}

int32_t SensorInterfaceService::GetDeviceSensorInfo(int32_t deviceId, std::vector<HdfSensorInformation> &info)
{
    if (deviceId != LOCAL_DEVICE) {
        info.clear();
        return HDF_ERR_INVALID_PARAM;
    }
    return GetAllSensorInfo(info);
}

int32_t SensorInterfaceService::Enable(const DeviceSensorInfo &info)
{
    return impl_->Enable(info, LEGACY_CLIENT, true);
}

int32_t SensorInterfaceService::Disable(const DeviceSensorInfo &info)
{
    return impl_->Enable(info, LEGACY_CLIENT, false);
}

int32_t SensorInterfaceService::EnableWithCallbackId(const DeviceSensorInfo &info, uint32_t id)
{
    return impl_->Enable(info, id, true);
}

int32_t SensorInterfaceService::DisableWithCallbackId(const DeviceSensorInfo &info, uint32_t id)
{
    return impl_->Enable(info, id, false);
}

int32_t SensorInterfaceService::SetBatch(const DeviceSensorInfo &info, int64_t sampling, int64_t report)
{
    return impl_->Batch(info, LEGACY_CLIENT, sampling, report);
}

int32_t SensorInterfaceService::SetBatchWithCallbackId(const DeviceSensorInfo &info, uint32_t id, int64_t sampling, int64_t report)
{
    return impl_->Batch(info, id, sampling, report);
}

int32_t SensorInterfaceService::Register(int32_t group, const sptr<ISensorCallback> &callback)
{
    (void)group;
    (void)callback;
    return HDF_ERR_NOT_SUPPORT;
}

int32_t SensorInterfaceService::RegisterAsync(int32_t group, const sptr<ISensorCallback> &callback)
{
    return impl_->Register(group, callback, LEGACY_CLIENT, true);
}

int32_t SensorInterfaceService::RegisterWithCallbackId(int32_t group, const sptr<ISensorCallback> &callback, uint32_t id)
{
    return impl_->Register(group, callback, id, true);
}

int32_t SensorInterfaceService::Unregister(int32_t group, const sptr<ISensorCallback> &callback)
{
    return impl_->Unregister(group, callback, LEGACY_CLIENT);
}

int32_t SensorInterfaceService::UnregisterAsync(int32_t group, const sptr<ISensorCallback> &callback)
{
    return impl_->Unregister(group, callback, LEGACY_CLIENT);
}

int32_t SensorInterfaceService::UnregisterWithCallbackId(int32_t group, const sptr<ISensorCallback> &callback, uint32_t id)
{
    return impl_->Unregister(group, callback, id);
}

int32_t SensorInterfaceService::SetMode(const DeviceSensorInfo &info, int32_t mode)
{
    return impl_->Find(info) != nullptr && (mode == 0 || mode == 1) ? HDF_SUCCESS : HDF_ERR_NOT_SUPPORT;
}

int32_t SensorInterfaceService::SetOption(const DeviceSensorInfo &info, uint32_t option)
{
    return impl_->Find(info) != nullptr && option == 0 ? HDF_SUCCESS : HDF_ERR_NOT_SUPPORT;
}

int32_t SensorInterfaceService::ReadData(const DeviceSensorInfo &, std::vector<HdfSensorEvents> &events)
{
    events.clear();
    return HDF_ERR_NOT_SUPPORT;
}

int32_t SensorInterfaceService::SetSdcSensor(const DeviceSensorInfo &, bool, int32_t)
{
    return HDF_ERR_NOT_SUPPORT;
}

int32_t SensorInterfaceService::GetSdcSensorInfo(std::vector<SdcSensorInfo> &info)
{
    info.clear();
    return HDF_ERR_NOT_SUPPORT;
}
int32_t SensorInterfaceService::RegSensorPlugCallBack(const sptr<ISensorPlugCallback> &)
{
    return HDF_ERR_NOT_SUPPORT;
}

int32_t SensorInterfaceService::UnRegSensorPlugCallBack(const sptr<ISensorPlugCallback> &)
{
    return HDF_ERR_NOT_SUPPORT;
}

extern "C" __attribute__((visibility("default"))) ISensorInterface *SensorInterfaceImplGetInstance()
{
    return new (std::nothrow) SensorInterfaceService();
}

extern "C" __attribute__((visibility("default"))) int32_t SensorInterfaceImplStopAll(ISensorInterface *service)
{
    return service == nullptr ? HDF_ERR_INVALID_PARAM : static_cast<SensorInterfaceService *>(service)->Shutdown();
}
}
