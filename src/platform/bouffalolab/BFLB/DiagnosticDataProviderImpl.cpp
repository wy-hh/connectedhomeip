/*
 *    Copyright (c) 2022 Project CHIP Authors
 *    All rights reserved.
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
#include <lib/support/CHIPMemString.h>
#include <platform/DiagnosticDataProvider.h>
#include <platform/internal/CHIPDeviceLayerInternal.h>
#include <string.h>

#include <platform/bouffalolab/common/DiagnosticDataProviderImpl.h>

extern "C" {
#include <bl_sys.h>
#if CHIP_DEVICE_CONFIG_ENABLE_WIFI
#if defined(BL602)
#include <rsn_supp/wpa.h>
#include <bl60x_fw_api.h>
#include <wifi_mgmr.h>
#else
/* The WiFi6 wifi_mgmr.h evaluates CONFIG_COMPAT_V2 with the Zephyr-style
 * IS_ENABLED() macro, which nothing in this standalone build defines.
 * Provide the autoconf-style evaluation (the Kconfig value is either 1 or
 * absent) instead of the previous unconditional #undef, which broke the
 * header's #if checks. */
#ifndef IS_ENABLED
#define IS_ENABLED(a) ((a) == 1)
#endif
#include <wifi_mgmr_ext.h>
#endif
#endif
}

#if defined(BL602)
extern struct wpa_sm gWpaSm;

namespace {
bool Wifi4SecurityIsOpen()
{
    return strlen(wifiMgmr.wifi_mgmr_stat_info.passphr) == 0;
}

bool Wifi4SecurityIsWpa()
{
    return gWpaSm.proto == WPA_PROTO_WPA;
}

bool Wifi4SecurityIsWpa2()
{
    return gWpaSm.proto == WPA_PROTO_RSN &&
        (gWpaSm.key_mgmt & (WPA_KEY_MGMT_IEEE8021X | WPA_KEY_MGMT_PSK | WPA_KEY_MGMT_PSK_SHA256 | WPA_KEY_MGMT_FT_PSK |
                            WPA_KEY_MGMT_IEEE8021X_SHA256 | WPA_KEY_MGMT_FT_IEEE8021X)) != 0;
}

bool Wifi4SecurityIsWpa3()
{
    return gWpaSm.proto == WPA_PROTO_RSN && (gWpaSm.key_mgmt & (WPA_KEY_MGMT_SAE | WPA_KEY_MGMT_FT_SAE)) != 0;
}
} // namespace
#endif

namespace chip {
namespace DeviceLayer {

CHIP_ERROR DiagnosticDataProviderImpl::GetBootReason(BootReasonType & bootReason)
{
#if defined(BL602)
    // This SDK's BL602 sys API does not expose a reset-reason query.
    bootReason = BootReasonType::kUnspecified;
    return CHIP_NO_ERROR;
#else
    BL_RST_REASON_E bootCause = bl_sys_rstinfo_get();

#if defined(BL618DG)
    // bl618dg_sys.h: POWER_ON / WATCHDOG / PDS_WAKEUP / HBN_WAKEUP / SOFTWARE
    if (bootCause == BL_RST_POWER_ON)
    {
        bootReason = BootReasonType::kPowerOnReboot;
    }
    else if (bootCause == BL_RST_WATCHDOG)
    {
        bootReason = BootReasonType::kHardwareWatchdogReset;
    }
    else if (bootCause == BL_RST_SOFTWARE)
    {
        bootReason = BootReasonType::kSoftwareReset;
    }
    else
    {
        bootReason = BootReasonType::kUnspecified;
    }
#else
    if (bootCause == BL_RST_POWER_OFF)
    {
        bootReason = BootReasonType::kPowerOnReboot;
    }
    else if (bootCause == BL_RST_HARDWARE_WATCHDOG)
    {
        bootReason = BootReasonType::kHardwareWatchdogReset;
    }
    else if (bootCause == BL_RST_FATAL_EXCEPTION)
    {
        bootReason = BootReasonType::kSoftwareReset;
    }
    else if (bootCause == BL_RST_SOFTWARE_WATCHDOG)
    {
        bootReason = BootReasonType::kSoftwareWatchdogReset;
    }
    else if (bootCause == BL_RST_SOFTWARE)
    {
        bootReason = BootReasonType::kSoftwareReset;
    }
    else if (bootCause == BL_RST_HBN)
    {
        bootReason = BootReasonType::kUnspecified;
    }
    else if (bootCause == BL_RST_BOD)
    {
        bootReason = BootReasonType::kBrownOutReset;
    }
    else
    {
        bootReason = BootReasonType::kUnspecified;
    }
#endif // defined(BL618DG)

    return CHIP_NO_ERROR;
#endif
}

#if CHIP_DEVICE_CONFIG_ENABLE_WIFI
CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiBssId(MutableByteSpan & BssId)
{
#if defined(BL602)
    if (ConnectivityMgrImpl()._IsWiFiStationConnected())
    {
        return CopySpanToMutableSpan(ByteSpan(wifiMgmr.wifi_mgmr_stat_info.bssid), BssId);
    }

    return CHIP_ERROR_READ_FAILED;

#else
    wifi_mgmr_connect_ind_stat_info_t statInfo;

    memset(&statInfo, 0, sizeof(wifi_mgmr_connect_ind_stat_info_t));
    if (ConnectivityMgrImpl()._IsWiFiStationConnected() && 0 == wifi_mgmr_sta_connect_ind_stat_get(&statInfo))
    {
        return CopySpanToMutableSpan(ByteSpan(statInfo.bssid), BssId);
    }

    return CHIP_ERROR_READ_FAILED;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiSecurityType(app::Clusters::WiFiNetworkDiagnostics::SecurityTypeEnum & securityType)
{
#if defined(BL602)
    if (ConnectivityMgrImpl()._IsWiFiStationConnected())
    {
        if (Wifi4SecurityIsOpen())
        {
            securityType = app::Clusters::WiFiNetworkDiagnostics::SecurityTypeEnum::kNone;
        }
        else if (Wifi4SecurityIsWpa())
        {
            securityType = app::Clusters::WiFiNetworkDiagnostics::SecurityTypeEnum::kWpa;
        }
        else if (Wifi4SecurityIsWpa2())
        {
            securityType = app::Clusters::WiFiNetworkDiagnostics::SecurityTypeEnum::kWpa2;
        }
        else if (Wifi4SecurityIsWpa3())
        {
            securityType = app::Clusters::WiFiNetworkDiagnostics::SecurityTypeEnum::kWpa3;
        }
        else
        {
            securityType = app::Clusters::WiFiNetworkDiagnostics::SecurityTypeEnum::kWep;
        }

        return CHIP_NO_ERROR;
    }

    return CHIP_ERROR_READ_FAILED;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiVersion(app::Clusters::WiFiNetworkDiagnostics::WiFiVersionEnum & wifiVersion)
{
#if defined(BL602)
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiChannelNumber(uint16_t & channelNumber)
{
#if defined(BL602)
    if (ConnectivityMgrImpl()._IsWiFiStationConnected())
    {
        channelNumber = wifiMgmr.channel;
        return CHIP_NO_ERROR;
    }

    return CHIP_ERROR_READ_FAILED;

#else
    wifi_mgmr_connect_ind_stat_info_t statInfo;

    memset(&statInfo, 0, sizeof(wifi_mgmr_connect_ind_stat_info_t));
    if (ConnectivityMgrImpl()._IsWiFiStationConnected() && 0 == wifi_mgmr_sta_connect_ind_stat_get(&statInfo))
    {
        channelNumber = statInfo.channel;
        return CHIP_NO_ERROR;
    }

    return CHIP_ERROR_READ_FAILED;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiRssi(int8_t & rssi)
{
#if defined(BL602)
    if (ConnectivityMgrImpl()._IsWiFiStationConnected())
    {
        rssi = wifiMgmr.wlan_sta.sta.rssi;
        return CHIP_NO_ERROR;
    }

    return CHIP_ERROR_READ_FAILED;

#else
    int tmp_rssi;
    if (ConnectivityMgrImpl()._IsWiFiStationConnected())
    {
        wifi_mgmr_sta_rssi_get(&tmp_rssi);
        rssi = (int8_t) tmp_rssi;
        return CHIP_NO_ERROR;
    }

    return CHIP_ERROR_READ_FAILED;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiBeaconLostCount(uint32_t & beaconLostCount)
{
#if defined(BL602) && defined(TD_DIAGNOSIS_STA)
    wifi_diagnosis_info_t * info;

    info = bl_diagnosis_get();
    if (info)
    {
        beaconLostCount = info->beacon_loss;
    }

    return CHIP_NO_ERROR;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiCurrentMaxRate(uint64_t & currentMaxRate)
{
#if defined(BL602)
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiPacketMulticastRxCount(uint32_t & packetMulticastRxCount)
{
#if defined(BL602) && defined(TD_DIAGNOSIS_STA)
    wifi_diagnosis_info_t * info;

    info = bl_diagnosis_get();
    if (info)
    {
        packetMulticastRxCount = info->multicast_recv;
    }

    return CHIP_NO_ERROR;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiPacketMulticastTxCount(uint32_t & packetMulticastTxCount)
{
#if defined(BL602) && defined(TD_DIAGNOSIS_STA)
    wifi_diagnosis_info_t * info;

    info = bl_diagnosis_get();
    if (info)
    {
        packetMulticastTxCount = info->multicast_send;
    }

    return CHIP_NO_ERROR;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiPacketUnicastRxCount(uint32_t & packetUnicastRxCount)
{
#if defined(BL602) && defined(TD_DIAGNOSIS_STA)
    wifi_diagnosis_info_t * info;

    info = bl_diagnosis_get();
    if (info)
    {
        packetUnicastRxCount = info->unicast_recv;
    }

    return CHIP_NO_ERROR;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiPacketUnicastTxCount(uint32_t & packetUnicastTxCount)
{
#if defined(BL602) && defined(TD_DIAGNOSIS_STA)
    wifi_diagnosis_info_t * info;

    info = bl_diagnosis_get();
    if (info)
    {
        packetUnicastTxCount = info->multicast_send;
    }

    return CHIP_NO_ERROR;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiOverrunCount(uint64_t & overrunCount)
{
#if defined(BL602) && defined(TD_DIAGNOSIS_STA)
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::ResetWiFiNetworkDiagnosticsCounts()
{
#if defined(BL602) && defined(TD_DIAGNOSIS_STA)
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}

CHIP_ERROR DiagnosticDataProviderImpl::GetWiFiBeaconRxCount(uint32_t & beaconRxCount)
{
#if defined(BL602) && defined(TD_DIAGNOSIS_STA)
    wifi_diagnosis_info_t * info;

    info = bl_diagnosis_get();
    if (info)
    {
        beaconRxCount = info->beacon_recv;
    }

    return CHIP_NO_ERROR;

#else
    return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;

#endif
}
#endif // CHIP_DEVICE_CONFIG_ENABLE_WIFI

} // namespace DeviceLayer
} // namespace chip
