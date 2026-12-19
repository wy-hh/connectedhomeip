/*
 *
 *    Copyright (c) 2021 Project CHIP Authors
 *
 *    Licensed under the Apache License, Version 2.0 (the "License");
 *    you may not use this file except in compliance with the License.
 *    You may obtain a copy of the License at
 *
 *        http://www.apache.org/licenses/LICENSE-2.0
 *
 *    Unless required by applicable law or agreed to in writing, software
 *    distributed under the License is distributed on an "AS IS" BASIS,
 *    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *    See the License for the specific language governing permissions and
 *    limitations under the License.
 */
#include <stdint.h>
#include <string.h>

#include <lwip/dhcp6.h>
#include <lwip/ethip6.h>
#include <lwip/igmp.h>
#include <lwip/ip4_addr.h>
#include <lwip/ip6_addr.h>
#include <lwip/netif.h>
#include <lwip/nd6.h>
#include <lwip/tcpip.h>
#include <platform/CHIPDeviceLayer.h>
#include <platform/bouffalolab/common/NetworkCommissioningDriver.h>
// Wi-Fi glue merged from wifi_mgmr_portable.c (see the definitions below the
// includes): the STA netif accessor shared with the SDK Matter examples'
// backbone/route hooks and the platform managers, plus the SDK scan wrapper.
// The Wi-Fi backend is selected by the SDK build (CONFIG_FHOST /
// CONFIG_WL80211, mutually exclusive); both backends ship the manager
// headers below with the same API and event codes.
#if defined(CONFIG_FHOST) && defined(CONFIG_WL80211)
#error "CONFIG_FHOST and CONFIG_WL80211 are mutually exclusive"
#endif

extern "C" {
#if defined(BL602)
#include <wifi_mgmr.h>
#include <wifi_mgmr_profile.h>
#include <wifi_mgmr_ext.h>
#include <async_event.h>
#else
#include <wifi_mgmr.h>
#include <wifi_mgmr_ext.h>
#include <async_event.h>
#endif
}

extern "C" struct netif * deviceInterface_getNetif(void)
{
#if defined(BL602)
    return wifi_mgmr_sta_netif_get();
#else
    // Public lwIP lookup by interface name: the SDK registers the STA as
    // "wl1" on both Wi-Fi backends. Callers must not hold the TCP/IP core
    // lock here (this getter takes it, and lwIP core locks do not recurse).
    LOCK_TCPIP_CORE();
    struct netif * net_if = netif_find("wl1");
    UNLOCK_TCPIP_CORE();

    return net_if;
#endif
}

// SDK scan wrapper for the Wi-Fi commissioning scan (file-local).
#if !defined(BL602)
static int wifi_start_scan(const uint8_t * ssid, uint32_t length)
{
    wifi_mgmr_scan_params_t config;

    memset(&config, 0, sizeof(wifi_mgmr_scan_params_t));
    if (length && length <= MGMR_SSID_LEN)
    {
#if defined(CONFIG_WL80211)
        config.ssid_length = (uint8_t) length;
        memcpy(config.ssid_array, ssid, length);
#else
        memcpy(config.ssid_array, ssid, length);
        config.ssid_length = length;
#endif
    }

    return wifi_mgmr_sta_scan(&config);
}
#endif

using namespace ::chip;
using namespace ::chip::DeviceLayer::Internal;
using namespace ::chip::Platform;

namespace chip {
namespace DeviceLayer {
namespace NetworkCommissioning {

#if defined(BL602)
namespace {
int GetScanAccessPointCount()
{
    int count = 0;
    for (auto & item : wifiMgmr.scan_items)
    {
        if (item.is_used && !wifi_mgmr_scan_item_is_timeout(&wifiMgmr, &item))
        {
            ++count;
        }
    }
    return count;
}

void CopyScanAccessPoints(wifi_mgmr_ap_item_t * result, int * resultCount, int scanType, const char * ssid)
{
    int count = 0;
    for (auto & item : wifiMgmr.scan_items)
    {
        if (!item.is_used || wifi_mgmr_scan_item_is_timeout(&wifiMgmr, &item) ||
            (scanType != 0 && (item.ssid_len != scanType || memcmp(item.ssid, ssid, item.ssid_len) != 0)))
        {
            continue;
        }
        const size_t length = item.ssid_len < sizeof(result[count].ssid) ? item.ssid_len : sizeof(result[count].ssid);
        memcpy(result[count].ssid, item.ssid, length);
        result[count].ssid_tail[0] = '\0';
        result[count].ssid_len = static_cast<uint32_t>(length);
        memcpy(result[count].bssid, item.bssid, sizeof(result[count].bssid));
        result[count].channel = item.channel;
        result[count].auth = item.auth;
        result[count].rssi = item.rssi;
        ++count;
    }
    *resultCount = count;
}
} // namespace
#endif

#if defined(BL602)
auto converter = [](const wifi_mgmr_ap_item_t & raw) -> WiFiScanResponse {
#else
auto converter = [](const wifi_mgmr_scan_item_t & raw) -> WiFiScanResponse {
#endif
    WiFiScanResponse item;

    item.security.SetRaw(raw.auth);
    item.ssidLen         = (uint32_t) (raw.ssid_len) < chip::DeviceLayer::Internal::kMaxWiFiSSIDLength
                ? raw.ssid_len
                : chip::DeviceLayer::Internal::kMaxWiFiSSIDLength;
    item.channel         = raw.channel;
    item.wiFiBand        = chip::DeviceLayer::NetworkCommissioning::WiFiBand::k2g4;
    item.signal.type     = WirelessSignalType::kdBm;
    item.signal.strength = raw.rssi;
    memcpy(item.ssid, raw.ssid, item.ssidLen);
    memcpy(item.bssid, raw.bssid, 6);

    return item;
};

// lwIP-side IP notification safety net (kGotIpv6Address / kGotIpAddress
// ChipDeviceEvents); defined at the bottom of this file, registered below.
extern "C" void network_netif_ext_callback(struct netif * nif, netif_nsc_reason_t reason,
                                             const netif_ext_callback_args_t * args);

// SDK-async-event -> ChipDeviceEvent adapter; defined at the bottom of this
// file, subscribed on the EV_WIFI filter during driver init.
#if defined(BL602)
extern "C" void wifi_event_handler(uint32_t code);
#else
extern "C" void wifi_event_handler(async_input_event_t ev, void * priv);
#endif

static netif_ext_callback_t sMatterNetifExtCallback;

// Wire the lwIP-side IP features (IGMP, IPv6 link-local + stateless DHCPv6)
// onto the station netif. Idempotent. Called from the netif ext callback on
// up/link-up transitions - NOT from driver init: init-time igmp_start() /
// nd6_restart_netif() schedule randomized TX timers that fire while the
// macsw vif_add confirmation is still in flight, and fhost_tx_req_do()
// dereferences the not-yet-assigned fhost_vif->mac_vif (boot crash in the
// tcpip thread). Association implies the macsw vif is registered, so the
// transitions owned by the callback cannot race with it.
static void EnsureWifiNetifIpWiring(struct netif * staNetif)
{
    if (!(staNetif->flags & NETIF_FLAG_IGMP))
    {
        // Some SDK backends do not enable IGMP in their netif init hook.
        staNetif->flags |= NETIF_FLAG_IGMP;
        const err_t error = igmp_start(staNetif);
        if (error != ERR_OK)
        {
            staNetif->flags &= ~NETIF_FLAG_IGMP;
            ChipLogError(DeviceLayer, "Failed to start IGMP: %d", error);
        }
    }

    staNetif->flags |= NETIF_FLAG_MLD6 | NETIF_FLAG_ETHERNET;
    staNetif->output_ip6 = ethip6_output;

    bool restartNd6 = false;
    if (ip6_addr_isany(netif_ip6_addr(staNetif, 0)))
    {
        netif_create_ip6_linklocal_address(staNetif, 1);
        restartNd6 = true;
    }

    if (!staNetif->ip6_autoconfig_enabled)
    {
        netif_set_ip6_autoconfig_enabled(staNetif, 1);
        restartNd6 = true;
    }

    if (restartNd6)
    {
        const err_t error = dhcp6_enable_stateless(staNetif);
        if (error != ERR_OK)
        {
            ChipLogError(DeviceLayer, "Failed to enable stateless DHCPv6: %d", error);
        }
        nd6_restart_netif(staNetif);
    }
}

CHIP_ERROR BflbWiFiDriver::Init(NetworkStatusChangeCallback * networkStatusChangeCallback)
{
#if defined(BL602)
    mpScanCallback         = nullptr;
    mpConnectCallback      = nullptr;
    mpStatusChangeCallback = networkStatusChangeCallback;

    if (bflb_matter_wifi_saved_network_load(mSavedNetwork.ssid, &mSavedNetwork.ssidLen, mSavedNetwork.credentials,
                                            &mSavedNetwork.credentialsLen) != 0)
    {
        mSavedNetwork.ssidLen = 0;
        mSavedNetwork.credentialsLen = 0;
        return CHIP_NO_ERROR;
    }

    mStagingNetwork = mSavedNetwork;
    return CHIP_NO_ERROR;

#else
    mpScanCallback         = nullptr;
    mpConnectCallback      = nullptr;
    mpStatusChangeCallback = networkStatusChangeCallback;

    // The platform owns the registration of its own SDK-event adapter: the
    // EV_WIFI filter feeds wifi_event_handler below. The examples'
    // matter_wifi.c adds the manager auto-reconnect enabler on the same
    // filter.
    async_register_event_filter(EV_WIFI, wifi_event_handler, NULL);

    // The lwIP core is up at this point (SDK SYSINIT). Register the netif
    // notification so address changes that bypass the SDK async events are
    // still reported to the Matter event loop. IGMP/IPv6 wiring moved into
    // network_netif_ext_callback() (up/link-up transitions): poking the
    // netif here scheduled randomized TX timers into the mac vif
    // registration window and crashed the tcpip thread.
    struct netif * staNetif = deviceInterface_getNetif();
    LOCK_TCPIP_CORE();
    netif_add_ext_callback(&sMatterNetifExtCallback, network_netif_ext_callback);

    if (staNetif != nullptr)
    {
        // Fast path: the SDK SYSINIT may have associated before this
        // registration, so the up/link-up transitions were missed.
        // Association implies the macsw vif is registered, so wiring here
        // cannot race with vif_add_cfm.
        if (netif_is_up(staNetif) && (staNetif->flags & NETIF_FLAG_LINK_UP))
        {
            EnsureWifiNetifIpWiring(staNetif);
        }
    }

    // The station may have completed DHCP/RA before this registration (SDK
    // SYSINIT with saved credentials): replay the current address state so
    // the connectivity state machine starts from reality.
    if (staNetif != NULL)
    {
        if (!ip4_addr_isany(netif_ip4_addr(staNetif)) && !ip4_addr_isany(netif_ip4_gw(staNetif)))
        {
            ChipDeviceEvent event;
            memset(&event, 0, sizeof(event));
            event.Type = DeviceEventType::kGotIpAddress;
            PlatformMgr().PostEventOrDie(&event);
        }

        for (int i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++)
        {
            if (!ip6_addr_islinklocal(netif_ip6_addr(staNetif, i)) && ip6_addr_ispreferred(netif_ip6_addr_state(staNetif, i)))
            {
                ChipDeviceEvent event;
                memset(&event, 0, sizeof(event));
                event.Type = DeviceEventType::kGotIpv6Address;
                PlatformMgr().PostEventOrDie(&event);
                break;
            }
        }
    }
    UNLOCK_TCPIP_CORE();

    // Saved-network storage is a product decision (see
    // bflb_matter_wifi_saved_network_load in NetworkCommissioningDriver.h).
    if (bflb_matter_wifi_saved_network_load(mSavedNetwork.ssid, &mSavedNetwork.ssidLen, mSavedNetwork.credentials,
                                            &mSavedNetwork.credentialsLen) != 0)
    {
        /** Not commissioned, SSID and Network Password not available. */
        return CHIP_NO_ERROR;
    }

    mStagingNetwork = mSavedNetwork;
    return CHIP_NO_ERROR;

#endif
}
void BflbWiFiDriver::Shutdown()
{
#if defined(BL602)
    mpStatusChangeCallback = nullptr;

#else
    mpStatusChangeCallback = nullptr;

#endif
}
CHIP_ERROR BflbWiFiDriver::CommitConfiguration()
{
#if defined(BL602)
    ChipLogProgress(NetworkProvisioning, "BflbWiFiDriver::CommitConfiguration");

    if (mStagingNetwork.ssidLen == 0)
    {
        VerifyOrReturnError(bflb_matter_wifi_saved_network_delete() == 0, CHIP_ERROR_PERSISTED_STORAGE_FAILED);
    }
    else
    {
        VerifyOrReturnError(bflb_matter_wifi_saved_network_store(mStagingNetwork.ssid, mStagingNetwork.ssidLen,
                                                                 mStagingNetwork.credentials, mStagingNetwork.credentialsLen) == 0,
                            CHIP_ERROR_PERSISTED_STORAGE_FAILED);
    }
    mSavedNetwork = mStagingNetwork;
    return CHIP_NO_ERROR;

#else
    ChipLogProgress(NetworkProvisioning, "BflbWiFiDriver::CommitConfiguration");

    // Storage backend is a product decision (see the
    // bflb_matter_wifi_saved_network_* hooks in NetworkCommissioningDriver.h):
    // committing an empty SSID removes the saved network.
    if (mStagingNetwork.ssidLen == 0)
    {
        VerifyOrReturnError(bflb_matter_wifi_saved_network_delete() == 0, CHIP_ERROR_PERSISTED_STORAGE_FAILED);
    }
    else
    {
        VerifyOrReturnError(bflb_matter_wifi_saved_network_store(mStagingNetwork.ssid, mStagingNetwork.ssidLen,
                                                                 mStagingNetwork.credentials, mStagingNetwork.credentialsLen) == 0,
                            CHIP_ERROR_PERSISTED_STORAGE_FAILED);
    }

    mSavedNetwork = mStagingNetwork;
    return CHIP_NO_ERROR;

#endif
}
CHIP_ERROR BflbWiFiDriver::RevertConfiguration()
{
#if defined(BL602)
    mStagingNetwork = mSavedNetwork;
    return CHIP_NO_ERROR;

#else
    mStagingNetwork = mSavedNetwork;
    return CHIP_NO_ERROR;

#endif
}
bool BflbWiFiDriver::NetworkMatch(const WiFiNetwork & network, ByteSpan networkId)
{
#if defined(BL602)
    return networkId.size() == network.ssidLen && memcmp(networkId.data(), network.ssid, network.ssidLen) == 0;

#else
    return networkId.size() == network.ssidLen && memcmp(networkId.data(), network.ssid, network.ssidLen) == 0;

#endif
}
Status BflbWiFiDriver::AddOrUpdateNetwork(ByteSpan ssid, ByteSpan credentials, MutableCharSpan & outDebugText,
                                          uint8_t & outNetworkIndex)
{
#if defined(BL602)
    outDebugText.reduce_size(0);
    outNetworkIndex = 0;

    VerifyOrReturnError(mStagingNetwork.ssidLen == 0 || NetworkMatch(mStagingNetwork, ssid), Status::kBoundsExceeded);
    VerifyOrReturnError(credentials.size() <= sizeof(mStagingNetwork.credentials), Status::kOutOfRange);
    VerifyOrReturnError(ssid.size() <= sizeof(mStagingNetwork.ssid), Status::kOutOfRange);

    memcpy(mStagingNetwork.credentials, credentials.data(), credentials.size());
    mStagingNetwork.credentialsLen = static_cast<decltype(mStagingNetwork.credentialsLen)>(credentials.size());

    memcpy(mStagingNetwork.ssid, ssid.data(), ssid.size());
    mStagingNetwork.ssidLen = static_cast<decltype(mStagingNetwork.ssidLen)>(ssid.size());

    return Status::kSuccess;

#else
    outDebugText.reduce_size(0);
    outNetworkIndex = 0;

    VerifyOrReturnError(mStagingNetwork.ssidLen == 0 || NetworkMatch(mStagingNetwork, ssid), Status::kBoundsExceeded);
    VerifyOrReturnError(credentials.size() <= sizeof(mStagingNetwork.credentials), Status::kOutOfRange);
    VerifyOrReturnError(ssid.size() <= sizeof(mStagingNetwork.ssid), Status::kOutOfRange);

    memcpy(mStagingNetwork.credentials, credentials.data(), credentials.size());
    mStagingNetwork.credentialsLen = static_cast<decltype(mStagingNetwork.credentialsLen)>(credentials.size());

    memcpy(mStagingNetwork.ssid, ssid.data(), ssid.size());
    mStagingNetwork.ssidLen = static_cast<decltype(mStagingNetwork.ssidLen)>(ssid.size());

    return Status::kSuccess;

#endif
}
Status BflbWiFiDriver::RemoveNetwork(ByteSpan networkId, MutableCharSpan & outDebugText, uint8_t & outNetworkIndex)
{
#if defined(BL602)
    outDebugText.reduce_size(0);
    outNetworkIndex = 0;

    VerifyOrReturnError(NetworkMatch(mStagingNetwork, networkId), Status::kNetworkIDNotFound);

    // Use empty ssid for representing invalid network
    mStagingNetwork.ssidLen = 0;
    return Status::kSuccess;

#else
    outDebugText.reduce_size(0);
    outNetworkIndex = 0;

    VerifyOrReturnError(NetworkMatch(mStagingNetwork, networkId), Status::kNetworkIDNotFound);

    // Use empty ssid for representing invalid network
    mStagingNetwork.ssidLen = 0;
    return Status::kSuccess;

#endif
}
Status BflbWiFiDriver::ReorderNetwork(ByteSpan networkId, uint8_t index, MutableCharSpan & outDebugText)
{
#if defined(BL602)
    outDebugText.reduce_size(0);

    // Only one network is supported now
    VerifyOrReturnError(index == 0, Status::kOutOfRange);
    VerifyOrReturnError(NetworkMatch(mStagingNetwork, networkId), Status::kNetworkIDNotFound);
    return Status::kSuccess;

#else
    outDebugText.reduce_size(0);

    // Only one network is supported now
    VerifyOrReturnError(index == 0, Status::kOutOfRange);
    VerifyOrReturnError(NetworkMatch(mStagingNetwork, networkId), Status::kNetworkIDNotFound);
    return Status::kSuccess;

#endif
}
CHIP_ERROR BflbWiFiDriver::ConnectWiFiNetwork(const char * ssid, uint8_t ssidLen, const char * key, uint8_t keyLen)
{
#if defined(BL602)
    char wifi_ssid[64] = { 0 };
    char passwd[64]    = { 0 };
    wifi_interface_t wifi_interface;

    ConnectivityMgrImpl().ChangeWiFiStationState(ConnectivityManager::kWiFiStationState_Connecting);

    memcpy(wifi_ssid, ssid, ssidLen);
    memcpy(passwd, key, keyLen);

    wifi_interface = wifi_mgmr_sta_enable();
    // Valid Credentials length are:
    // - 0 bytes: Unsecured (open) connection
    // - 5 bytes: WEP-64 passphrase
    // - 10 hexadecimal ASCII characters: WEP-64 40-bit hex raw PSK
    // - 13 bytes: WEP-128 passphrase
    // - 26 hexadecimal ASCII characters: WEP-128 104-bit hex raw PSK
    // - 8..63 bytes: WPA/WPA2/WPA3 passphrase
    // - 64 bytes: WPA/WPA2/WPA3 raw hex PSK
    // Note 10 hex WEP64 and 13 bytes / 26 hex WEP128 passphrase are covered by 8~63 bytes WPA passphrase, so we don't check WEP64
    // hex and WEP128 passphrase.
    if (keyLen == BflbWiFiDriver::WiFiCredentialLength::kOpen || keyLen == BflbWiFiDriver::WiFiCredentialLength::kWEP64 ||
        (keyLen >= BflbWiFiDriver::WiFiCredentialLength::kMinWPAPSK && keyLen <= BflbWiFiDriver::WiFiCredentialLength::kMaxWPAPSK))
    {

        if (keyLen == BflbWiFiDriver::WiFiCredentialLength::kOpen)
        {
            wifi_mgmr_sta_connect(&wifi_interface, wifi_ssid, NULL, NULL, NULL, 0, 0);
        }
        else
        {
            wifi_mgmr_sta_connect(&wifi_interface, wifi_ssid, passwd, NULL, NULL, 0, 0);
        }
    }
    else
    {
        return CHIP_ERROR_INVALID_STRING_LENGTH;
    }

    return CHIP_NO_ERROR;

#else
    // Called both by ConnectNetwork (commissioning) and
    // ConnectivityManagerImpl::ConnectProvisionedWiFiNetwork
    // (auto-reconnect): skip the connect request when the station is
    // already associated with this network, the SDK auto-reconnect owns
    // such a link and a new attempt would only bounce it.
    if (IsConnectedTo(ssid, ssidLen))
    {
        ChipLogProgress(NetworkProvisioning, "Already connected to SSID, skipping connect");
        return CHIP_NO_ERROR;
    }

    wifi_mgmr_sta_connect_params_t conn_param = { 0 };

    ConnectivityMgrImpl().ChangeWiFiStationState(ConnectivityManager::kWiFiStationState_Connecting);

    // Bounds check added to prevent buffer overflow vulnerabilities.
#if defined(CONFIG_WL80211)
    VerifyOrReturnError(ssidLen < sizeof(conn_param.ssid), CHIP_ERROR_BUFFER_TOO_SMALL);
    VerifyOrReturnError(keyLen < sizeof(conn_param.key), CHIP_ERROR_BUFFER_TOO_SMALL);
    memcpy(conn_param.ssid, ssid, ssidLen);
    conn_param.ssid[ssidLen] = '\0';
    if (keyLen != 0)
    {
        memcpy(conn_param.key, key, keyLen);
        conn_param.key[keyLen] = '\0';
    }
#else
    VerifyOrReturnError(ssidLen <= sizeof(conn_param.ssid), CHIP_ERROR_BUFFER_TOO_SMALL);
    memcpy(conn_param.ssid, ssid, ssidLen);
    conn_param.ssid_len = ssidLen;
    if (keyLen != 0)
    {
        VerifyOrReturnError(keyLen <= sizeof(conn_param.key), CHIP_ERROR_BUFFER_TOO_SMALL);
        memcpy(conn_param.key, key, keyLen);
        conn_param.key_len = keyLen;
    }
#endif

    conn_param.freq1         = 0;
    conn_param.freq2         = 0;
    conn_param.use_dhcp      = 1;
    conn_param.pmf_cfg       = 1;
    conn_param.quick_connect = 1;
    conn_param.timeout_ms    = -1;

    VerifyOrReturnError(wifi_mgmr_sta_connect(&conn_param) == 0, CHIP_ERROR_INTERNAL);
    return CHIP_NO_ERROR;

#endif
}
void BflbWiFiDriver::OnConnectWiFiNetwork(bool isConnected)
{
#if defined(BL602)
    if (mpConnectCallback)
    {
        if (isConnected)
        {
            mpConnectCallback->OnResult(Status::kSuccess, CharSpan(), 0);
        }
        else
        {
            mpConnectCallback->OnResult(Status::kUnknownError, CharSpan(), 0);
        }
        mpConnectCallback = nullptr;
    }

#else
    if (mpConnectCallback)
    {
        if (isConnected)
        {
            mpConnectCallback->OnResult(Status::kSuccess, CharSpan(), 0);
        }
        else
        {
            mpConnectCallback->OnResult(Status::kUnknownError, CharSpan(), 0);
        }
        mpConnectCallback = nullptr;
    }

#endif
}
void BflbWiFiDriver::ConnectNetwork(ByteSpan networkId, ConnectCallback * callback)
{
#if defined(BL602)
    CHIP_ERROR err          = CHIP_NO_ERROR;
    Status networkingStatus = Status::kSuccess;

    VerifyOrExit(NetworkMatch(mStagingNetwork, networkId), networkingStatus = Status::kNetworkIDNotFound);
    VerifyOrExit(mpConnectCallback == nullptr, networkingStatus = Status::kUnknownError);
    ChipLogProgress(NetworkProvisioning, "BL NetworkCommissioningDelegate: SSID: %s", NullTerminated(networkId).c_str());

    // Skip the connect request when the station is already associated with
    // this network: the SDK auto-reconnect owns such a link and a new
    // connect attempt would only bounce it. The callback is resolved here
    // (ConnectWiFiNetwork cannot: no ConnectCallback flows through it).
    if (IsConnectedTo(mStagingNetwork.ssid, mStagingNetwork.ssidLen))
    {
        ChipLogProgress(NetworkProvisioning, "Already connected to SSID, skipping connect");
        callback->OnResult(Status::kSuccess, CharSpan(), 0);
        return;
    }

    err               = ConnectWiFiNetwork(reinterpret_cast<const char *>(mStagingNetwork.ssid), mStagingNetwork.ssidLen,
                                           reinterpret_cast<const char *>(mStagingNetwork.credentials), mStagingNetwork.credentialsLen);
    mpConnectCallback = callback;

exit:
    if (err != CHIP_NO_ERROR)
    {
        networkingStatus = Status::kUnknownError;
    }
    if (networkingStatus != Status::kSuccess)
    {
        ChipLogError(NetworkProvisioning, "Failed to connect to WiFi network: %" CHIP_ERROR_FORMAT, err.Format());
        mpConnectCallback = nullptr;
        callback->OnResult(networkingStatus, CharSpan(), 0);
    }

#else
    CHIP_ERROR err          = CHIP_NO_ERROR;
    Status networkingStatus = Status::kSuccess;

    VerifyOrExit(NetworkMatch(mStagingNetwork, networkId), networkingStatus = Status::kNetworkIDNotFound);
    VerifyOrExit(mpConnectCallback == nullptr, networkingStatus = Status::kUnknownError);
    ChipLogProgress(NetworkProvisioning, "BL NetworkCommissioningDelegate: SSID: %s", NullTerminated(networkId).c_str());

    // Skip the connect request when the station is already associated with
    // this network: the SDK auto-reconnect owns such a link and a new
    // connect attempt would only bounce it. The callback is resolved here
    // (ConnectWiFiNetwork cannot: no ConnectCallback flows through it).
    if (IsConnectedTo(mStagingNetwork.ssid, mStagingNetwork.ssidLen))
    {
        ChipLogProgress(NetworkProvisioning, "Already connected to SSID, skipping connect");
        callback->OnResult(Status::kSuccess, CharSpan(), 0);
        return;
    }

    err               = ConnectWiFiNetwork(reinterpret_cast<const char *>(mStagingNetwork.ssid), mStagingNetwork.ssidLen,
                                           reinterpret_cast<const char *>(mStagingNetwork.credentials), mStagingNetwork.credentialsLen);
    mpConnectCallback = callback;

exit:
    if (err != CHIP_NO_ERROR)
    {
        networkingStatus = Status::kUnknownError;
    }
    if (networkingStatus != Status::kSuccess)
    {
        ChipLogError(NetworkProvisioning, "Failed to connect to WiFi network: %" CHIP_ERROR_FORMAT, err.Format());
        mpConnectCallback = nullptr;
        callback->OnResult(networkingStatus, CharSpan(), 0);
    }

#endif
}
void BflbWiFiDriver::ScanNetworks(ByteSpan ssid, WiFiDriver::ScanCallback * callback)
{
#if defined(BL602)
    if (callback != nullptr)
    {
        mpScanCallback  = nullptr;
        mScanSSIDlength = 0;

        if (ssid.size() <= sizeof(mScanSSID) && 0 == wifi_mgmr_scan(nullptr, nullptr))
        {
            memcpy(mScanSSID, ssid.data(), ssid.size());
            mScanSSIDlength = ssid.size();
            mpScanCallback  = callback;
        }
        else
        {
            callback->OnFinished(Status::kUnknownError, CharSpan(), nullptr);
        }
    }

#else
    if (callback != nullptr)
    {
        mpScanCallback  = nullptr;
        mScanSSIDlength = 0;

        if (ssid.size() <= sizeof(mScanSSID) && 0 == wifi_start_scan(ssid.data(), ssid.size()))
        {
            memcpy(mScanSSID, ssid.data(), ssid.size());
            mScanSSIDlength = ssid.size();
            mpScanCallback  = callback;
        }
        else
        {
            callback->OnFinished(Status::kUnknownError, CharSpan(), nullptr);
        }
    }

#endif
}
void BflbWiFiDriver::OnScanWiFiNetworkDone()
{
#if defined(BL602)
    int ap_num                        = 0;
    wifi_mgmr_ap_item_t * pScanResult = nullptr;

    ap_num = GetScanAccessPointCount();
    if (ap_num)
    {
        pScanResult = (wifi_mgmr_ap_item_t *) pvPortMalloc(ap_num * sizeof(wifi_mgmr_ap_item_t));
    }
    if (pScanResult)
    {
        CopyScanAccessPoints(pScanResult, &ap_num, mScanSSIDlength, mScanSSID);
    }
    else
    {
        ap_num = 0;
    }

    TEMPORARY_RETURN_IGNORED DeviceLayer::SystemLayer().ScheduleLambda([ap_num, pScanResult]() {
        if (GetInstance().mpScanCallback)
        {
            BflbScanResponseIterator iter(ap_num, pScanResult, converter);
            GetInstance().mpScanCallback->OnFinished(Status::kSuccess, CharSpan(), &iter);
        }
        else
        {
            ChipLogError(DeviceLayer, "can't find the ScanCallback function");
        }
    });

    if (pScanResult)
    {
        vPortFree(pScanResult);
    }
    mScanSSIDlength = 0;

#else
    uint32_t nums                          = wifi_mgmr_sta_scanlist_nums_get();
    struct wifi_mgmr_scan_item * pScanList = nullptr;
    wifi_mgmr_scan_item_t * pScanResult    = nullptr;
    uint32_t scanResultNum                 = 0;

    if (nums)
    {
        pScanList = (struct wifi_mgmr_scan_item *) MemoryAlloc(nums * sizeof(wifi_mgmr_scan_item_t));
        if (pScanList && wifi_mgmr_sta_scanlist_dump(pScanList, nums))
        {
            if (mScanSSIDlength)
            {
                for (uint32_t i = 0; i < nums; i++)
                {
                    if (mScanSSIDlength == pScanList[i].ssid_len && memcmp(pScanList[i].ssid, mScanSSID, mScanSSIDlength) == 0)
                    {
                        pScanResult   = &pScanList[i];
                        scanResultNum = 1;
                        break;
                    }
                }
            }
            else
            {
                pScanResult   = pScanList;
                scanResultNum = nums;
            }
        }
    }

    CHIP_ERROR err = DeviceLayer::SystemLayer().ScheduleLambda([scanResultNum, pScanResult, pScanList]() {
        if (GetInstance().mpScanCallback)
        {
            BflbScanResponseIterator iter(scanResultNum, pScanResult, converter);
            GetInstance().mpScanCallback->OnFinished(Status::kSuccess, CharSpan(), &iter);
            GetInstance().mpScanCallback = nullptr;
        }
        else
        {
            ChipLogError(DeviceLayer, "can't find the ScanCallback function");
        }

        if (pScanList)
        {
            MemoryFree(pScanList);
        }
    });
    if (err != CHIP_NO_ERROR)
    {
        ChipLogError(DeviceLayer, "can't schedule the scan result processing: %" CHIP_ERROR_FORMAT, err.Format());
        if (mpScanCallback)
        {
            mpScanCallback->OnFinished(Status::kUnknownError, CharSpan(), nullptr);
            mpScanCallback = nullptr;
        }
        if (pScanList)
        {
            MemoryFree(pScanList);
        }
    }
    mScanSSIDlength = 0;

#endif
}

CHIP_ERROR GetConfiguredNetwork(Network & network)
{
#if defined(BL602)
    wifi_mgmr_profile_msg_t profile = {};
    if (wifi_mgmr_profile_get_by_idx(&wifiMgmr, &profile, wifiMgmr.profile_active_index) == 0)
    {
        memcpy(network.networkID, profile.ssid, profile.ssid_len);
        network.networkIDLen = profile.ssid_len;
        return CHIP_NO_ERROR;
    }
    return CHIP_ERROR_INTERNAL;
#else
    wifi_mgmr_connect_ind_stat_info_t statInfo;

    memset(&statInfo, 0, sizeof(wifi_mgmr_connect_ind_stat_info_t));
    if (0 == wifi_mgmr_sta_connect_ind_stat_get(&statInfo))
    {
        memcpy(network.networkID, statInfo.ssid, strlen(statInfo.ssid));
        network.networkIDLen = strlen(statInfo.ssid);
        return CHIP_NO_ERROR;
    }

    return CHIP_ERROR_INTERNAL;
#endif
}

bool BflbWiFiDriver::IsConnectedTo(const char * ssid, uint8_t ssidLen)
{
    if (ConnectivityManagerImpl().GetWiFiStationState() != ConnectivityManager::kWiFiStationState_Connected)
    {
        return false;
    }

    Network connectedNetwork;
    return GetConfiguredNetwork(connectedNetwork) == CHIP_NO_ERROR && connectedNetwork.networkIDLen == ssidLen &&
        memcmp(connectedNetwork.networkID, ssid, ssidLen) == 0;
}
void BflbWiFiDriver::OnNetworkStatusChange()
{
#if defined(BL602)
    Network configuredNetwork;
    bool staConnected = false;

    VerifyOrReturn(mpStatusChangeCallback != nullptr);
    CHIP_ERROR err = GetConfiguredNetwork(configuredNetwork);
    if (err != CHIP_NO_ERROR)
    {
        ChipLogError(DeviceLayer, "Failed to get configured network when updating network status: %s", err.AsString());
        return;
    }

    if (ConnectivityManagerImpl().GetWiFiStationState() == ConnectivityManager::kWiFiStationState_Connected)
    {
        staConnected = true;
    }

    if (staConnected)
    {
        mpStatusChangeCallback->OnNetworkingStatusChange(
            Status::kSuccess, MakeOptional(ByteSpan(configuredNetwork.networkID, configuredNetwork.networkIDLen)), NullOptional);
        return;
    }
    mpStatusChangeCallback->OnNetworkingStatusChange(
        Status::kUnknownError, MakeOptional(ByteSpan(configuredNetwork.networkID, configuredNetwork.networkIDLen)),
        MakeOptional(GetLastDisconnectReason()));

#else
    Network configuredNetwork;

    VerifyOrReturn(mpStatusChangeCallback != nullptr);
    if (GetConfiguredNetwork(configuredNetwork) != CHIP_NO_ERROR)
    {
        return;
    }

    if (ConnectivityManagerImpl().GetWiFiStationState() == ConnectivityManager::kWiFiStationState_Connected)
    {
        mpStatusChangeCallback->OnNetworkingStatusChange(
            Status::kSuccess, MakeOptional(ByteSpan(configuredNetwork.networkID, configuredNetwork.networkIDLen)), NullOptional);
    }
    else
    {
        mpStatusChangeCallback->OnNetworkingStatusChange(
            Status::kUnknownError, MakeOptional(ByteSpan(configuredNetwork.networkID, configuredNetwork.networkIDLen)),
            MakeOptional(GetLastDisconnectReason()));
    }

#endif
}
CHIP_ERROR BflbWiFiDriver::SetLastDisconnectReason(const ChipDeviceEvent * event)
{
#if defined(BL602)
    uint16_t status_code, reason_code;

    wifi_mgmr_conn_result_get(&status_code, &reason_code);
    mLastDisconnectedReason = reason_code;

    return CHIP_NO_ERROR;

#else
#if defined(CONFIG_WL80211)
    mLastDisconnectedReason = wifi_mgmr_sta_info_reason_code_get();
#else
    mLastDisconnectedReason = wifi_mgmr_sta_info_status_code_get();
#endif

    return CHIP_NO_ERROR;

#endif
}
int32_t BflbWiFiDriver::GetLastDisconnectReason()
{
#if defined(BL602)
    return mLastDisconnectedReason;

#else
    return mLastDisconnectedReason;

#endif
}

size_t BflbWiFiDriver::WiFiNetworkIterator::Count()
{
    return mDriver->mStagingNetwork.ssidLen == 0 ? 0 : 1;
}

bool BflbWiFiDriver::WiFiNetworkIterator::Next(Network & item)
{
    if (mExhausted || mDriver->mStagingNetwork.ssidLen == 0)
    {
        return false;
    }
    memcpy(item.networkID, mDriver->mStagingNetwork.ssid, mDriver->mStagingNetwork.ssidLen);
    item.networkIDLen = mDriver->mStagingNetwork.ssidLen;
    item.connected    = false;
    mExhausted        = true;

    Network connectedNetwork;
    CHIP_ERROR err = GetConfiguredNetwork(connectedNetwork);
    if (err == CHIP_NO_ERROR)
    {
        if (connectedNetwork.networkIDLen == item.networkIDLen &&
            memcmp(connectedNetwork.networkID, item.networkID, item.networkIDLen) == 0)
        {
            item.connected = true;
        }
    }
    return true;
}

void NetworkEventHandler(const ChipDeviceEvent * event, intptr_t arg)
{
    if (!(DeviceEventType::IsPlatformSpecific(event->Type) && DeviceEventType::IsPublic(event->Type)))
    {
        return;
    }

    switch (event->Type)
    {
    case DeviceEventType::kWiFiOnScanDone:
        BflbWiFiDriver::GetInstance().OnScanWiFiNetworkDone();
        break;
    case DeviceEventType::kWiFiOnConnecting:
        ConnectivityMgrImpl().ChangeWiFiStationState(ConnectivityManager::kWiFiStationState_Connecting);
        ConnectivityMgrImpl().OnConnectivityChanged(deviceInterface_getNetif());
        break;
    case DeviceEventType::kWiFiOnConnected:
        BflbWiFiDriver::GetInstance().OnNetworkStatusChange();
        break;
    case DeviceEventType::kGotIpAddress:
        ConnectivityMgrImpl().ChangeWiFiStationState(ConnectivityManagerImpl::kWiFiStationState_Connected);
        ConnectivityMgrImpl().OnConnectivityChanged(deviceInterface_getNetif());
        break;
    case DeviceEventType::kGotIpv6Address:
        ConnectivityMgrImpl().ChangeWiFiStationState(ConnectivityManagerImpl::kWiFiStationState_Connected);
        ConnectivityMgrImpl().OnConnectivityChanged(deviceInterface_getNetif());
        break;
    case DeviceEventType::kWiFiOnDisconnected:
        if (ConnectivityManager::kWiFiStationState_Connecting == ConnectivityMgrImpl().GetWiFiStationState())
        {
            ConnectivityMgrImpl().ChangeWiFiStationState(ConnectivityManager::kWiFiStationState_Connecting_Failed);
        }
        break;
    case DeviceEventType::kPlatformBflbRebootRequest:
        // Handled by the application layer, which owns the reboot decision.
        break;
    default:
        ChipLogProgress(DeviceLayer, "Undefined network commission event type %x.\r\n", event->Type);
        break;
    }
}

// Matter notification netif callback: watches IP address changes and
// posts kGotIpv6Address / kGotIpAddress ChipDeviceEvents. BL602 registers it
// from the Matter example startup; other BFLB backends register it in Init.
extern "C" void network_netif_ext_callback(struct netif * nif, netif_nsc_reason_t reason,
                                          const netif_ext_callback_args_t * args)
{
    ChipDeviceEvent event;

    memset(&event, 0, sizeof(ChipDeviceEvent));

    // Wire the IP stack features when the station interface becomes
    // operational (first association and every re-association). At this
    // point the macsw vif is registered, so igmp_start/nd6_restart cannot
    // race with the vif registration window.
    if ((LWIP_NSC_STATUS_CHANGED | LWIP_NSC_LINK_CHANGED) & reason)
    {
        // Only act when the interface is actually up AND linked: this is
        // the first moment the macsw vif is guaranteed to be registered.
        if (nif == deviceInterface_getNetif() && netif_is_up(nif) && netif_is_link_up(nif))
        {
            EnsureWifiNetifIpWiring(nif);
        }
    }

    if (((LWIP_NSC_IPV6_ADDR_STATE_CHANGED | LWIP_NSC_IPV6_SET) & reason) && args)
    {
        const uint8_t addrIndex = args->ipv6_addr_state_changed.addr_index;
        if (addrIndex >= LWIP_IPV6_NUM_ADDRESSES)
        {
            return;
        }

        const uint8_t addressState = netif_ip6_addr_state(nif, addrIndex);
        if (ip6_addr_islinklocal(netif_ip6_addr(nif, addrIndex)))
        {
            return;
        }

        if (addressState != args->ipv6_addr_state_changed.old_state && ip6_addr_ispreferred(addressState))
        {
            event.Type = DeviceEventType::kGotIpv6Address;
            PlatformMgr().PostEventOrDie(&event);
        }
    }

    if ((LWIP_NSC_IPV4_SETTINGS_CHANGED & reason) && args)
    {
        if (!ip4_addr_isany(netif_ip4_addr(nif)) && !ip4_addr_isany(netif_ip4_gw(nif)))
        {
            event.Type = DeviceEventType::kGotIpAddress;
            PlatformMgr().PostEventOrDie(&event);
        }
    }
}

#if defined(BL602)
extern "C" void wifi_event_handler(uint32_t code)
{
    ChipDeviceEvent event;
    memset(&event, 0, sizeof(event));
    switch (code)
    {
    case CODE_WIFI_ON_SCAN_DONE:
        event.Type = DeviceEventType::kWiFiOnScanDone;
        PlatformMgr().PostEventOrDie(&event);
        break;
    case CODE_WIFI_ON_CONNECTING:
        event.Type = DeviceEventType::kWiFiOnConnecting;
        PlatformMgr().PostEventOrDie(&event);
        break;
    case CODE_WIFI_ON_CONNECTED:
        event.Type = DeviceEventType::kWiFiOnConnected;
        PlatformMgr().PostEventOrDie(&event);
        break;
    case CODE_WIFI_ON_GOT_IP:
        event.Type = DeviceEventType::kGotIpAddress;
        PlatformMgr().PostEventOrDie(&event);
        break;
    case CODE_WIFI_ON_DISCONNECT:
        event.Type = DeviceEventType::kWiFiOnDisconnected;
        PlatformMgr().PostEventOrDie(&event);
        break;
    default:
        break;
    }
}
#else
extern "C" void wifi_event_handler(async_input_event_t ev, void * priv)
{
    // Bridge only the SDK Wi-Fi events Matter consumes into the Matter
    // event loop; registered on the EV_WIFI filter by BflbWiFiDriver::Init.
    // IP-address notifications arrive via the lwIP netif callback
    // (matter_netif_ext_callback, which reflects the actual netif state and
    // also covers static addressing). Manager auto-reconnect is enabled by
    // the SDK Matter examples.
    ChipDeviceEvent event;
    (void) priv;

    memset(&event, 0, sizeof(ChipDeviceEvent));

    switch (ev->code)
    {
    case CODE_WIFI_ON_SCAN_DONE:
        event.Type = DeviceEventType::kWiFiOnScanDone;
        PlatformMgr().PostEventOrDie(&event);
        break;
    case CODE_WIFI_ON_CONNECTING:
        event.Type = DeviceEventType::kWiFiOnConnecting;
        PlatformMgr().PostEventOrDie(&event);
        break;
    case CODE_WIFI_ON_CONNECTED:
        event.Type = DeviceEventType::kWiFiOnConnected;
        PlatformMgr().PostEventOrDie(&event);
        break;
    case CODE_WIFI_ON_DISCONNECT:
        event.Type = DeviceEventType::kWiFiOnDisconnected;
        PlatformMgr().PostEventOrDie(&event);
        break;
    default:
        break;
    }
}
#endif

} // namespace NetworkCommissioning
} // namespace DeviceLayer
} // namespace chip
// #endif // CHIP_DEVICE_CONFIG_ENABLE_WIFI
