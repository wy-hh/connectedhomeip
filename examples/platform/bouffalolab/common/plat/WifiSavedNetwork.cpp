/*
 *
 *    Copyright (c) 2026 Project CHIP Authors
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

/**
 * Default saved-Wi-Fi-network storage for the Bouffalo Lab examples, backed
 * by the BflbConfig key-value store (the same keys, and therefore the same
 * on-flash layout, the platform layer used before the storage hooks were
 * introduced). Products override the hooks to keep the credentials
 * elsewhere (MFD, secure file, cloud cache); see
 * platform/bouffalolab/common/NetworkCommissioningDriver.h.
 */

#include <lib/core/CHIPError.h>

#include <platform/bouffalolab/common/BflbConfig.h>
#include <platform/bouffalolab/common/NetworkCommissioningDriver.h>

using namespace chip;
using namespace chip::DeviceLayer;
using namespace chip::DeviceLayer::Internal;

extern "C" int bflb_matter_wifi_saved_network_load(char * ssid, uint8_t * ssidLen, char * credentials, uint8_t * credentialsLen)
{
    size_t readSsidLen = 0;
    size_t readCredLen = 0;

    if (BflbConfig::ReadKVS(BflbConfig::kConfigKey_WiFiPassword, credentials, kMaxWiFiKeyLength, &readCredLen, 0) != CHIP_NO_ERROR)
    {
        return 1; // not commissioned
    }
    if (BflbConfig::ReadKVS(BflbConfig::kConfigKey_WiFiSSID, ssid, kMaxWiFiSSIDLength, &readSsidLen, 0) != CHIP_NO_ERROR ||
        readSsidLen == 0 || readSsidLen > UINT8_MAX)
    {
        return 1;
    }

    *ssidLen        = static_cast<uint8_t>(readSsidLen);
    *credentialsLen = static_cast<uint8_t>(readCredLen);
    return 0;
}

extern "C" int bflb_matter_wifi_saved_network_store(const char * ssid, uint8_t ssidLen, const char * credentials,
                                                    uint8_t credentialsLen)
{
    if (BflbConfig::WriteKVS(BflbConfig::kConfigKey_WiFiSSID, ssid, ssidLen) != CHIP_NO_ERROR)
    {
        return 1;
    }

    // lfs_kv rejects empty values; an open network stores no password key.
    if ((credentialsLen != 0 &&
         BflbConfig::WriteKVS(BflbConfig::kConfigKey_WiFiPassword, credentials, credentialsLen) != CHIP_NO_ERROR) ||
        (credentialsLen == 0 && BflbConfig::ClearKVS(BflbConfig::kConfigKey_WiFiPassword) != CHIP_NO_ERROR))
    {
        return 1;
    }

    return 0;
}

extern "C" int bflb_matter_wifi_saved_network_delete(void)
{
    // Best effort: deleting a never-stored network still succeeds.
    TEMPORARY_RETURN_IGNORED BflbConfig::ClearKVS(BflbConfig::kConfigKey_WiFiSSID);
    TEMPORARY_RETURN_IGNORED BflbConfig::ClearKVS(BflbConfig::kConfigKey_WiFiPassword);
    return 0;
}
