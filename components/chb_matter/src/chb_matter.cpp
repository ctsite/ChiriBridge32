// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Matter device: one robot vacuum, commissioned over the network only.
// Apple Home, for one, wants every robot vacuum to be a device of its own
// rather than one behind a bridge, so the node is the robot itself: the root
// and one endpoint (mt_vac.cpp). With several robots the person chooses
// which one that is.
//
// The passcode, discriminator and salt are made on first use and kept in the
// factory partition.

#include "chb_matter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>

#include <app/server/Server.h>
#include <crypto/CHIPCryptoPAL.h>
#include <esp_matter.h>
#include <esp_matter_providers.h>
#include <lib/support/Span.h>
#include <platform/CommissionableDataProvider.h>
#include <platform/ESP32/ConfigurationManagerImpl.h>
#include <platform/internal/GenericDeviceInstanceInfoProvider.h>
#include <setup_payload/OnboardingCodesUtil.h>
#include <system/SystemClock.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "chb_core.h"
#include "chb_identity.h"
#include "chb_net.h"
#include "chb_settings.h"
#include "mt_priv.h"
#if CONFIG_ETH_USE_OPENETH
#include <platform/ESP32/NetworkCommissioningDriver.h>
#endif

using namespace esp_matter;
using namespace chip::app::Clusters;

static const char *TAG = "matter";

// esp-matter allocates its data model, a good many small blocks, from
// internal RAM only or from PSRAM only, chosen at build time. One
// image serves boards with PSRAM and without, so the linker sends its
// allocations here (CMakeLists.txt): PSRAM first, internal RAM when there
// is no PSRAM or it is full. Internal RAM is what TLS, task stacks and the
// network run short of.
extern "C" IRAM_ATTR void *__wrap__Z21esp_matter_mem_callocjj(size_t n, size_t size)
{
    return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

extern "C" IRAM_ATTR void *__wrap__Z22esp_matter_mem_reallocPvj(void *ptr, size_t size)
{
    return heap_caps_realloc_prefer(ptr, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// The longest a commissioning window may stay open on a commissioned
// device (Matter 5.4.2.3).
#define PAIRING_WINDOW_S (15 * 60)

// ---- Commissioning data -----------------------------------------------------

namespace {

constexpr uint32_t kIterations = 1000;

class BridgeCommissionableData : public chip::DeviceLayer::CommissionableDataProvider {
public:
    CHIP_ERROR Init(uint32_t passcode, uint16_t discriminator, const uint8_t salt[16])
    {
        mPasscode = passcode;
        mDiscriminator = discriminator;
        memcpy(mSalt, salt, sizeof(mSalt));
        chip::Crypto::Spake2pVerifier verifier;
        ReturnErrorOnFailure(verifier.Generate(kIterations, chip::ByteSpan(mSalt), mPasscode));
        chip::MutableByteSpan out(mVerifier);
        ReturnErrorOnFailure(verifier.Serialize(out));
        mVerifierLen = out.size();
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetSetupDiscriminator(uint16_t &d) override
    {
        d = mDiscriminator;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR SetSetupDiscriminator(uint16_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
    CHIP_ERROR GetSpake2pIterationCount(uint32_t &n) override
    {
        n = kIterations;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetSpake2pSalt(chip::MutableByteSpan &buf) override
    {
        return chip::CopySpanToMutableSpan(chip::ByteSpan(mSalt), buf);
    }
    CHIP_ERROR GetSpake2pVerifier(chip::MutableByteSpan &buf, size_t &len) override
    {
        len = mVerifierLen;
        return chip::CopySpanToMutableSpan(chip::ByteSpan(mVerifier, mVerifierLen), buf);
    }
    CHIP_ERROR GetSetupPasscode(uint32_t &p) override
    {
        p = mPasscode;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR SetSetupPasscode(uint32_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }

private:
    uint32_t mPasscode = 0;
    uint16_t mDiscriminator = 0;
    uint8_t mSalt[16] = {};
    uint8_t mVerifier[chip::Crypto::kSpake2p_VerifierSerialized_Length] = {};
    size_t mVerifierLen = 0;
};

// What Basic Information says about the node: the robot's maker, model and
// serial number, in place of the SDK's test values. Everything else comes
// from the SDK's own provider: the vendor and product ID, which are test
// ones, and the firmware version, which is the bridge's. Matter allows 32
// bytes for each text.
char s_product[33], s_serial[33];

class RobotInstanceInfo
    : public chip::DeviceLayer::Internal::GenericDeviceInstanceInfoProvider<chip::DeviceLayer::Internal::ESP32Config> {
public:
    RobotInstanceInfo()
        : GenericDeviceInstanceInfoProvider(chip::DeviceLayer::ConfigurationManagerImpl::GetDefaultInstance())
    {
    }
    CHIP_ERROR GetVendorName(char *buf, size_t n) override { return copy("Roborock", buf, n); }
    CHIP_ERROR GetProductName(char *buf, size_t n) override { return copy(s_product, buf, n); }
    CHIP_ERROR GetSerialNumber(char *buf, size_t n) override { return copy(s_serial, buf, n); }

private:
    static CHIP_ERROR copy(const char *s, char *buf, size_t n)
    {
        VerifyOrReturnError(strlen(s) < n, CHIP_ERROR_BUFFER_TOO_SMALL);
        strcpy(buf, s);
        return CHIP_NO_ERROR;
    }
};

BridgeCommissionableData s_data;
bool s_started;
std::atomic<bool> s_waiting; // for a first robot
uint32_t s_passcode;
uint16_t s_discriminator;

} // namespace

// The name in the commissionable announcement (DNS-SD "DN"), which
// controllers show while adding the robot; chip_project_config.h points the
// SDK at it. Filled in before Matter starts.
extern "C" char chb_matter_device_name[33];
char chb_matter_device_name[33];

static bool passcode_ok(uint32_t p)
{
    if (p == 0 || p > 99999998 || p == 12345678 || p == 87654321) {
        return false;
    }
    for (uint32_t d = 1; d <= 9; d++) {
        if (p == d * 11111111) {
            return false;
        }
    }
    return true;
}

static void hex_encode(const uint8_t *in, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) {
        sprintf(out + i * 2, "%02x", in[i]);
    }
}

static bool hex_decode(const char *in, uint8_t *out, size_t n)
{
    if (strlen(in) != n * 2) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(in + i * 2, "%2x", &v) != 1) {
            return false;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

static esp_err_t load_codes(void)
{
    char pass[12], disc[8], salt_hex[40];
    uint8_t salt[16];
    if (chb_fctry_get_str("mt_pass", pass, sizeof(pass)) && chb_fctry_get_str("mt_disc", disc, sizeof(disc)) &&
        chb_fctry_get_str("mt_salt", salt_hex, sizeof(salt_hex)) && hex_decode(salt_hex, salt, sizeof(salt))) {
        s_passcode = (uint32_t)strtoul(pass, NULL, 10);
        s_discriminator = (uint16_t)(strtoul(disc, NULL, 10) & 0xFFF);
    } else {
        do {
            s_passcode = esp_random() % 100000000;
        } while (!passcode_ok(s_passcode));
        s_discriminator = (uint16_t)(esp_random() & 0xFFF);
        esp_fill_random(salt, sizeof(salt));
        snprintf(pass, sizeof(pass), "%08lu", (unsigned long)s_passcode);
        snprintf(disc, sizeof(disc), "%u", s_discriminator);
        hex_encode(salt, sizeof(salt), salt_hex);
        if (chb_fctry_set_str("mt_pass", pass) != ESP_OK || chb_fctry_set_str("mt_disc", disc) != ESP_OK ||
            chb_fctry_set_str("mt_salt", salt_hex) != ESP_OK) {
            ESP_LOGE(TAG, "Matter setup code could not be stored; it will change at the next start");
        }
        ESP_LOGI(TAG, "New Matter setup code made for this bridge");
    }
    if (!passcode_ok(s_passcode)) {
        return ESP_ERR_INVALID_STATE;
    }
    return s_data.Init(s_passcode, s_discriminator, salt) == CHIP_NO_ERROR ? ESP_OK : ESP_FAIL;
}

// ---- Events ---------------------------------------------------------------------

// Let a controller commission the node, unless it already can. Matter
// opens the window by itself only at a start without fabrics; a node
// that keeps a fabric (Apple keeps one per iPhone after the robot is
// removed from Home) could otherwise never be added again. Called with
// the stack lock held.
static void open_pairing(const char *why)
{
    chip::CommissioningWindowManager &w = chip::Server::GetInstance().GetCommissioningWindowManager();
    if (w.IsCommissioningWindowOpen()) {
        return;
    }
    CHIP_ERROR e = w.OpenBasicCommissioningWindow(chip::System::Clock::Seconds32(PAIRING_WINDOW_S));
    if (e == CHIP_NO_ERROR) {
        ESP_LOGI(TAG, "Pairing open for %d minutes (%s)", PAIRING_WINDOW_S / 60, why);
    } else {
        ESP_LOGW(TAG, "Pairing could not be opened: %" CHIP_ERROR_FORMAT, e.Format());
    }
}

static void on_event(const ChipDeviceEvent *event, intptr_t arg)
{
    (void)arg;
    switch (event->Type) {
    case chip::DeviceLayer::DeviceEventType::kCommissioningComplete:
        ESP_LOGI(TAG, "Commissioning complete");
        break;
    case chip::DeviceLayer::DeviceEventType::kFabricRemoved:
        ESP_LOGI(TAG, "A controller was removed");
        if (chip::Server::GetInstance().GetFabricTable().FabricCount() == 0) {
            open_pairing("no controller left");
        }
        break;
    case chip::DeviceLayer::DeviceEventType::kDnssdInitialized:
        chb_net_mdns_delegate();
        break;
    default:
        break;
    }
}

static esp_err_t on_attribute(attribute::callback_type_t type, uint16_t ep, uint32_t cluster, uint32_t attr,
                              esp_matter_attr_val_t *val, void *ctx)
{
    (void)type;
    (void)ep;
    (void)cluster;
    (void)attr;
    (void)val;
    (void)ctx;
    return ESP_OK; // everything a controller can change arrives as a command (mt_vac.cpp)
}

static esp_err_t on_identify(identification::callback_type_t type, uint16_t ep, uint8_t effect, uint8_t variant,
                             void *ctx)
{
    (void)ep;
    (void)effect;
    (void)variant;
    (void)ctx;
    if (type != identification::STOP) {
        mt_vac_locate();
    }
    return ESP_OK;
}

// ---- The robot ---------------------------------------------------------------------

// The one chosen, else the first the bridge has.
static bool pick(chb_vac_t *v)
{
    char id[CHB_ID_LEN];
    chb_platform_matter_vac(id, sizeof(id));
    if (id[0] && chb_core_vac(id, v)) {
        return true;
    }
    char(*ids)[CHB_ID_LEN] = static_cast<char(*)[CHB_ID_LEN]>(calloc(CHB_VACS_MAX, CHB_ID_LEN));
    const bool found = ids && chb_core_vacs(ids) > 0 && chb_core_vac(ids[0], v);
    free(ids);
    return found;
}

static void describe(const chb_vac_t &v)
{
    const char *product = rr_model_name(v.model);
    chb_utf8_cut(s_product, sizeof(s_product), product ? product : v.model[0] ? v.model : "Robot vacuum");
    chb_utf8_cut(s_serial, sizeof(s_serial), v.serial[0] ? v.serial : v.id); // as in HomeKit
    chb_utf8_cut(chb_matter_device_name, sizeof(chb_matter_device_name), v.name[0] ? v.name : s_product);
}

// Home Assistant, for one, calls the device by its NodeLabel. It holds the
// robot's name, through renaming and a change of robot, until a controller
// writes one of its own there: the last name written here is kept, and any
// other in its place is left alone.
void mt_set_label(const char *name)
{
    namespace Attr = BasicInformation::Attributes;
    char now[33] = "", ours[33] = "", want[33];
    chb_utf8_cut(want, sizeof(want), name);
    esp_matter_attr_val_t v = esp_matter_invalid(NULL);
    {
        lock::ScopedChipStackLock lock(portMAX_DELAY);
        if (attribute::get_val(chip::kRootEndpointId, BasicInformation::Id, Attr::NodeLabel::Id, &v) != ESP_OK) {
            return;
        }
    }
    snprintf(now, sizeof(now), "%.*s", v.val.a.b ? static_cast<int>(v.val.a.s) : 0,
             v.val.a.b ? reinterpret_cast<const char *>(v.val.a.b) : "");
    free(v.val.a.b); // a copy made for the caller
    chb_settings_get_str("matter", "label", ours, sizeof(ours));
    if (!want[0] || strcmp(now, want) == 0 || (now[0] && strcmp(now, ours) != 0)) {
        return;
    }
    // Kept first: a restart in between must not make it look foreign.
    esp_matter_attr_val_t to = esp_matter_char_str(want, strlen(want));
    if (chb_settings_set_str("matter", "label", want) != ESP_OK ||
        attribute::report(chip::kRootEndpointId, BasicInformation::Id, Attr::NodeLabel::Id, &to) != ESP_OK) {
        ESP_LOGW(TAG, "The robot's name could not be set");
    }
}

// ---- Platform ---------------------------------------------------------------------

static esp_err_t launch(const chb_vac_t &v)
{
    // One line for every attribute reported, changed or not, which would
    // push everything else out of the log within a few hours.
    esp_log_level_set("esp_matter_attribute", ESP_LOG_WARN);
    // And two for every router advertisement, several a minute where a Thread
    // border router is on the network.
    esp_log_level_set("ROUTE_HOOK", ESP_LOG_WARN);
    describe(v);
    set_custom_commissionable_data_provider(&s_data);
    static RobotInstanceInfo info;
    set_custom_device_instance_info_provider(&info);
    node::config_t cfg;
    node_t *node = node::create(&cfg, on_attribute, on_identify);
    if (!node) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = mt_vac_create(node, v);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "The robot's endpoint could not be made");
        return err;
    }
    err = esp_matter::start(on_event);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Matter failed to start");
        return err;
    }
    s_started = true;
    chb_net_mdns_delegate();
    err = mt_vac_run();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "The robot can't be followed");
        return err;
    }
    ESP_LOGI(TAG, "Matter started with %s", v.slug);
    return ESP_OK;
}

static void launch_task(void *arg)
{
    chb_vac_t *v = static_cast<chb_vac_t *>(arg);
    launch(*v);
    free(v);
    vTaskDelete(NULL);
}

// Called from the core's task, which must not wait for Matter to start.
static void on_list(chb_event_t ev, const char *id, const char *what, void *ctx)
{
    (void)id;
    (void)what;
    (void)ctx;
    if (ev != CHB_EV_LIST || !s_waiting.exchange(false)) {
        return;
    }
    chb_vac_t *v = static_cast<chb_vac_t *>(malloc(sizeof(*v)));
    if (!v || !pick(v) || xTaskCreate(launch_task, "chb_mt_start", 8192, v, 4, NULL) != pdPASS) {
        free(v);
        s_waiting = true;
    }
}

static esp_err_t mt_start(void)
{
    if (s_started || s_waiting) {
        return ESP_OK;
    }
    esp_err_t err = load_codes();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Matter setup code could not be prepared");
        return err;
    }
    chb_vac_t v;
    if (pick(&v)) {
        return launch(v);
    }
    // A node without the robot would pair as something it isn't. Until there
    // is one, no pairing code either (mt_pairing).
    ESP_LOGI(TAG, "Matter starts once the bridge has a robot");
    s_waiting = true;
    chb_core_subscribe(on_list, NULL);
    on_list(CHB_EV_LIST, "", "", NULL); // one that was added meanwhile
    return ESP_OK;
}

// Apple Home commissions twice for each home: one fabric for the home
// (Apple, 0x1349) and one for the iPhone's own list of Matter accessories
// (Apple Keychain, 0x1384, under Settings, General, Matter Accessories).
// The page counts them as one ecosystem while both are there.
static constexpr uint16_t kVidApple = 0x1349;
static constexpr uint16_t kVidAppleKeychain = 0x1384;

static int ecosystems(const chip::FabricTable &table)
{
    bool apple = false;
    for (const chip::FabricInfo &f : table) {
        apple = apple || static_cast<uint16_t>(f.GetVendorId()) == kVidApple;
    }
    int n = 0;
    for (const chip::FabricInfo &f : table) {
        n += apple && static_cast<uint16_t>(f.GetVendorId()) == kVidAppleKeychain ? 0 : 1;
    }
    return n;
}

static int mt_controllers(void)
{
    if (!s_started) {
        return 0;
    }
    lock::ScopedChipStackLock lock(portMAX_DELAY);
    return ecosystems(chip::Server::GetInstance().GetFabricTable());
}

static esp_err_t mt_pairing(chb_pairing_t *out)
{
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    chip::RendezvousInformationFlags flags(chip::RendezvousInformationFlag::kOnNetwork);
    char manual[24] = "";
    char qr[48] = "";
    {
        lock::ScopedChipStackLock lock(portMAX_DELAY);
        // Whoever is shown the code can use it: the page asks again every
        // few seconds while it shows the code, so pairing stays open as
        // long as the code is on screen and closes by itself after that.
        open_pairing("pairing code shown");
        chip::MutableCharSpan m(manual, sizeof(manual) - 1);
        if (GetManualPairingCode(m, flags) == CHIP_NO_ERROR) {
            manual[m.size()] = '\0';
        }
        chip::MutableCharSpan q(qr, sizeof(qr) - 1);
        if (GetQRCode(q, flags) == CHIP_NO_ERROR) {
            qr[q.size()] = '\0';
        }
        const chip::FabricTable &table = chip::Server::GetInstance().GetFabricTable();
        for (const chip::FabricInfo &f : table) {
            if (out->n_list >= CHB_PAIRINGS_MAX) {
                break;
            }
            chb_pairing_entry_t *e = &out->list[out->n_list++];
            e->id = f.GetFabricIndex();
            e->vendor_id = static_cast<uint16_t>(f.GetVendorId());
            chip::CharSpan label = f.GetFabricLabel();
            size_t n = label.size() < sizeof(e->label) - 1 ? label.size() : sizeof(e->label) - 1;
            memcpy(e->label, label.data(), n);
            e->label[n] = '\0';
        }
        out->controllers = ecosystems(table);
        out->paired = table.FabricCount() > 0;
    }
    // 11 digits shown as 4-3-4.
    if (strlen(manual) == 11) {
        snprintf(out->code, sizeof(out->code), "%.4s-%.3s-%.4s", manual, manual + 4, manual + 7);
    } else {
        strlcpy(out->code, manual, sizeof(out->code));
    }
    strlcpy(out->setup_uri, qr, sizeof(out->setup_uri));
    out->factory = false;
    return ESP_OK;
}

// As a controller's RemoveFabric does, for one fabric or every fabric; the
// last one's removal opens pairing (on_event).
static esp_err_t mt_unpair(int id, int *removed, bool *restarts)
{
    *removed = 0;
    *restarts = false;
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    lock::ScopedChipStackLock lock(portMAX_DELAY);
    chip::Server &server = chip::Server::GetInstance();
    chip::FabricTable &table = server.GetFabricTable();
    chip::FabricIndex idx[CHIP_CONFIG_MAX_FABRICS];
    int n = 0;
    for (const chip::FabricInfo &f : table) {
        if (n < CHIP_CONFIG_MAX_FABRICS && (id < 0 || f.GetFabricIndex() == id)) {
            idx[n++] = f.GetFabricIndex();
        }
    }
    if (id >= 0 && !n) {
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t res = ESP_OK;
    for (int i = 0; i < n; i++) {
        CHIP_ERROR e = table.Delete(idx[i]);
        if (e != CHIP_NO_ERROR) {
            ESP_LOGW(TAG, "Fabric %u could not be removed: %" CHIP_ERROR_FORMAT, idx[i], e.Format());
            res = ESP_FAIL;
            continue;
        }
        server.GetSecureSessionManager().ExpireAllSessionsForFabric(idx[i]);
        (*removed)++;
    }
    ESP_LOGW(TAG, "Removed %d of %d fabrics from the settings page; %u left", *removed, n, table.FabricCount());
    return res;
}

static const chb_platform_t s_platform = {
    .id = "matter",
    .start = mt_start,
    .pairing = mt_pairing,
    .controllers = mt_controllers,
    .unpair = mt_unpair,
};

extern "C" const chb_platform_t *chb_matter_platform(void)
{
    return &s_platform;
}

#if CONFIG_ETH_USE_OPENETH
// The emulator's build: Matter would set up the Ethernet card again, which
// the bridge already has (chb_net_emulator.c). CMakeLists.txt lets this one win.
CHIP_ERROR chip::DeviceLayer::NetworkCommissioning::ESPEthernetDriver::Init(
    chip::DeviceLayer::NetworkCommissioning::Internal::BaseDriver::NetworkStatusChangeCallback *)
{
    return CHIP_NO_ERROR;
}
#endif
