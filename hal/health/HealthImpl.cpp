#define LOG_TAG "health-p4note"

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <memory>
#include <optional>
#include <string_view>

#include <android-base/logging.h>
#include <android/binder_interface_utils.h>
#include <health-impl/Health.h>
#include <health/utils.h>

#ifndef CHARGER_FORCE_NO_UI
#define CHARGER_FORCE_NO_UI 0
#endif

#if !CHARGER_FORCE_NO_UI
#include <health-impl/ChargerUtils.h>
#endif

using aidl::android::hardware::health::BatteryCapacityLevel;
using aidl::android::hardware::health::BatteryStatus;
using aidl::android::hardware::health::HalHealthLoop;
using aidl::android::hardware::health::Health;
using aidl::android::hardware::health::HealthInfo;
using aidl::android::hardware::health::IHealth;

#if !CHARGER_FORCE_NO_UI
using aidl::android::hardware::health::charger::ChargerCallback;
using aidl::android::hardware::health::charger::ChargerModeMain;
#endif

#define CHARGER_SYSFS_PATH "/sys/class/power_supply/smb347-usb/"
#define CHARGER_STATUS_SYSFS_PATH CHARGER_SYSFS_PATH "status"
#define CHARGER_ONLINE_SYSFS_PATH CHARGER_SYSFS_PATH "online"

#define BATTERY_SYSFS_PATH "/sys/class/power_supply/max170xx_battery/"
#define BATTERY_CHARGE_COUNTER BATTERY_SYSFS_PATH "charge_counter"
#define BATTERY_CURRENT_NOW BATTERY_SYSFS_PATH "current_now"
#define BATTERY_CURRENT_AVG BATTERY_SYSFS_PATH "current_avg"
#define BATTERY_CAPACITY BATTERY_SYSFS_PATH "capacity"
#define BATTERY_CHARGE_FULL BATTERY_SYSFS_PATH "charge_full"

namespace {

static int read_sysfs(const char* path, char* buf, size_t size) {
    char* cp = NULL;
    int fd = open(path, O_RDONLY);
    if (fd == -1) {
        LOG(ERROR) << "Could not open '" << path << "'";
        return -1;
    }
    ssize_t count = TEMP_FAILURE_RETRY(read(fd, buf, size - 1));
    if (count > 0) {
        buf[count] = '\0';
        cp = (char*)memrchr(buf, '\n', count);
    }
    if (cp)
        *cp = '\0';
    else if (count <= 0)
        buf[0] = '\0';
    close(fd);
    return count;
}

static int read_sysfs_int32_t(const char* path, int32_t* result) {
    const int SIZE = 16;
    char buf[SIZE];
    int ret = read_sysfs(path, buf, SIZE);
    if (ret > 0) {
        *result = atol(buf);
    }
    return ret;
}

static ndk::ScopedAStatus read_sysfs_status(const char* path, int32_t* out) {
    int32_t result = 0;
    if (read_sysfs_int32_t(path, &result) <= 0) {
        return ndk::ScopedAStatus::fromServiceSpecificError(IHealth::STATUS_UNKNOWN);
    }
    *out = result;
    return ndk::ScopedAStatus::ok();
}

class HealthImpl : public Health {
  public:
    using Health::Health;

    ndk::ScopedAStatus getChargeCounterUah(int32_t* out) override {
        return read_sysfs_status(BATTERY_CHARGE_COUNTER, out);
    }

    ndk::ScopedAStatus getCurrentNowMicroamps(int32_t* out) override {
        return read_sysfs_status(BATTERY_CURRENT_NOW, out);
    }

    ndk::ScopedAStatus getCurrentAverageMicroamps(int32_t* out) override {
        return read_sysfs_status(BATTERY_CURRENT_AVG, out);
    }

    ndk::ScopedAStatus getCapacity(int32_t* out) override {
        return read_sysfs_status(BATTERY_CAPACITY, out);
    }

    ndk::ScopedAStatus getChargeStatus(BatteryStatus* out) override;

    std::optional<bool> ShouldKeepScreenOn() override { return false; }

  protected:
    void UpdateHealthInfo(HealthInfo* health_info) override;
};

ndk::ScopedAStatus HealthImpl::getChargeStatus(BatteryStatus* out) {
    const int SIZE = 16;
    char buf[SIZE];
    if (read_sysfs(CHARGER_STATUS_SYSFS_PATH, buf, SIZE) <= 0) {
        LOG(VERBOSE) << "Could not read charger file at '" << CHARGER_STATUS_SYSFS_PATH << "'";
        *out = BatteryStatus::UNKNOWN;
        return ndk::ScopedAStatus::fromServiceSpecificError(IHealth::STATUS_UNKNOWN);
    }

    LOG(VERBOSE) << "Current device state: '" << buf << "'";
    if (strcmp("Charging", buf) == 0) {
        // charger is plugged in, check current to see whether device is charging
        int32_t result = 0;
        if (read_sysfs_int32_t(BATTERY_CURRENT_NOW, &result) <= 0) {
            *out = BatteryStatus::UNKNOWN;
        } else if (result > 0) {
            *out = BatteryStatus::CHARGING;
        } else {
            *out = BatteryStatus::NOT_CHARGING;
        }
    } else if (strcmp("Full", buf) == 0) {
        *out = BatteryStatus::FULL;
    } else if (strcmp("Not charging", buf) == 0) {
        *out = BatteryStatus::NOT_CHARGING;
    } else if (strcmp("Discharging", buf) == 0) {
        *out = BatteryStatus::DISCHARGING;
    } else {
        LOG(VERBOSE) << "Unknown charger state";
        *out = BatteryStatus::UNKNOWN;
        return ndk::ScopedAStatus::fromServiceSpecificError(IHealth::STATUS_UNKNOWN);
    }

    return ndk::ScopedAStatus::ok();
}

void HealthImpl::UpdateHealthInfo(HealthInfo* hinfo) {
    // online stays set while the charger is attached, also when it reports
    // "Full" or "Not charging"
    int32_t online = 0;
    int read = read_sysfs_int32_t(CHARGER_ONLINE_SYSFS_PATH, &online);
    hinfo->chargerUsbOnline = read > 0 && online;

    hinfo->batteryPresent = true;

    int32_t result = 0;
    read = read_sysfs_int32_t(BATTERY_CAPACITY, &result);
    hinfo->batteryLevel = result;
    if (read > 0) {
        if (result <= 3) hinfo->batteryCapacityLevel = BatteryCapacityLevel::CRITICAL;
        else if (result <= 15) hinfo->batteryCapacityLevel = BatteryCapacityLevel::LOW;
        else if (result >= 99) hinfo->batteryCapacityLevel = BatteryCapacityLevel::FULL;
        else if (result >= 80) hinfo->batteryCapacityLevel = BatteryCapacityLevel::HIGH;
        else hinfo->batteryCapacityLevel = BatteryCapacityLevel::NORMAL;
    } else {
        hinfo->batteryCapacityLevel = BatteryCapacityLevel::UNKNOWN;
    }

    result = 0;
    read_sysfs_int32_t(BATTERY_CURRENT_AVG, &result);
    hinfo->batteryCurrentAverageMicroamps = result;

    result = 0;
    read_sysfs_int32_t(BATTERY_CHARGE_FULL, &result);
    hinfo->batteryFullChargeDesignCapacityUah = result;

    hinfo->batteryChargeTimeToFullNowSeconds = -1;
}

}  // namespace

static constexpr const char* gInstanceName = "default";
static constexpr std::string_view gChargerArg{"--charger"};

int main(int argc, char** argv) {
#ifdef __ANDROID_RECOVERY__
    android::base::InitLogging(argv, android::base::KernelLogger);
#endif

    auto config = std::make_unique<healthd_config>();
    ::android::hardware::health::InitHealthdConfig(config.get());
    auto binder = ndk::SharedRefBase::make<HealthImpl>(gInstanceName, std::move(config));

    if (argc >= 2 && argv[1] == gChargerArg) {
#if !CHARGER_FORCE_NO_UI
        return ChargerModeMain(binder, std::make_shared<ChargerCallback>(binder));
#endif
        LOG(INFO) << "Starting charger mode without UI.";
    } else {
        LOG(INFO) << "Starting health HAL.";
    }

    auto hal_health_loop = std::make_shared<HalHealthLoop>(binder, binder);
    return hal_health_loop->StartLoop();
}
