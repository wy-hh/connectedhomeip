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

#include <lwip/dhcp6.h>
#include <lwip/ip6_addr.h>
#include <lwip/netif.h>
#include <lwip/netifapi.h>
#include <lwip/nd6.h>

#include <lib/support/SafePointerCast.h>
#include <platform/CHIPDeviceLayer.h>
#include <platform/bouffalolab/BFLB/NetworkCommissioningDriver.h>
#include <platform/bouffalolab/common/CHIPDevicePlatformEvent.h>
#include <platform/bouffalolab/common/NetworkCommissioningDriver.h>

namespace chip {
namespace DeviceLayer {
namespace NetworkCommissioning {

using namespace chip::DeviceLayer::Internal;

static netif_ext_callback_t netifExtCallback;

void network_netif_ext_callback(struct netif * netif, netif_nsc_reason_t reason, const netif_ext_callback_args_t * args);

namespace {
err_t configure_ethernet_netif(struct netif * netif)
{
    netif_add_ext_callback(&netifExtCallback, network_netif_ext_callback);

    bool restartNd6 = false;
    if (ip6_addr_isany(netif_ip6_addr(netif, 0)))
    {
        netif_create_ip6_linklocal_address(netif, 1);
        restartNd6 = true;
    }
    if (!netif->ip6_autoconfig_enabled)
    {
        netif_set_ip6_autoconfig_enabled(netif, 1);
        restartNd6 = true;
    }
    if (restartNd6)
    {
        const err_t error = dhcp6_enable_stateless(netif);
        if (error != ERR_OK)
        {
            ChipLogError(DeviceLayer, "Failed to enable stateless DHCPv6: %d", error);
        }
        nd6_restart_netif(netif);
    }

    return ERR_OK;
}

void remove_ethernet_netif_callback(struct netif *)
{
    netif_remove_ext_callback(&netifExtCallback);
}

void EthernetNetworkEventHandler(const ChipDeviceEvent * event, intptr_t)
{
    if (event->Type == DeviceEventType::kGotIpv6Address)
    {
        ChipLogProgress(DeviceLayer, "Handling kGotIpv6Address event");
        ConnectivityMgrImpl().OnConnectivityChanged(deviceInterface_getNetif());
    }
    else if (event->Type == DeviceEventType::kEthernetNetworkChanged)
    {
        ConnectivityMgrImpl().OnConnectivityChanged(deviceInterface_getNetif());
    }
}

} // namespace

void network_netif_ext_callback(struct netif * netif, netif_nsc_reason_t reason, const netif_ext_callback_args_t * args)
{
    if (netif != deviceInterface_getNetif())
    {
        return;
    }

    if (((LWIP_NSC_IPV6_ADDR_STATE_CHANGED | LWIP_NSC_IPV6_SET) & reason) && args)
    {
        const uint8_t addrIndex = args->ipv6_addr_state_changed.addr_index;
        if (addrIndex < LWIP_IPV6_NUM_ADDRESSES)
        {
            const uint8_t addressState = netif_ip6_addr_state(netif, addrIndex);
            if (addressState != args->ipv6_addr_state_changed.old_state && ip6_addr_ispreferred(addressState))
            {
                const bool isLinkLocal = ip6_addr_islinklocal(netif_ip6_addr(netif, addrIndex));
                ChipLogProgress(DeviceLayer, "Posting kGotIpv6Address for %s IPv6 address %s",
                                isLinkLocal ? "link-local" : "non-link-local", ip6addr_ntoa(netif_ip6_addr(netif, addrIndex)));
                ChipDeviceEvent ipv6Event{};
                ipv6Event.Type = DeviceEventType::kGotIpv6Address;
                PlatformMgr().PostEventOrDie(&ipv6Event);

                if (isLinkLocal)
                {
                    ChipDeviceEvent interfaceEvent{};
                    interfaceEvent.Type = DeviceEventType::kInterfaceIpAddressChanged;
                    interfaceEvent.InterfaceIpAddressChanged.Type = InterfaceIpChangeType::kIpV6_Assigned;
                    ChipLogProgress(DeviceLayer, "Posting kInterfaceIpAddressChanged for link-local IPv6 address %s",
                                    ip6addr_ntoa(netif_ip6_addr(netif, addrIndex)));
                    PlatformMgr().PostEventOrDie(&interfaceEvent);
                }
            }
        }
    }

    if (reason & (LWIP_NSC_LINK_CHANGED | LWIP_NSC_STATUS_CHANGED | LWIP_NSC_IPV4_SETTINGS_CHANGED | LWIP_NSC_IPV6_SET |
                  LWIP_NSC_IPV6_ADDR_STATE_CHANGED))
    {
        ChipDeviceEvent event{};
        event.Type = DeviceEventType::kEthernetNetworkChanged;
        PlatformMgr().PostEventOrDie(&event);
    }
}

CHIP_ERROR BflbEthernetDriver::Init(BaseDriver::NetworkStatusChangeCallback * networkStatusChangeCallback)
{
    (void) networkStatusChangeCallback;
    struct netif * netif = deviceInterface_getNetif();
    VerifyOrReturnError(netif != nullptr, CHIP_ERROR_INCORRECT_STATE);

    CHIP_ERROR err = PlatformMgr().AddEventHandler(EthernetNetworkEventHandler, 0);
    ReturnErrorOnFailure(err);

    const err_t lwipError = netifapi_netif_common(netif, nullptr, configure_ethernet_netif);
    if (lwipError != ERR_OK)
    {
        PlatformMgr().RemoveEventHandler(EthernetNetworkEventHandler, 0);
        ChipLogError(DeviceLayer, "Failed to configure Ethernet netif: %d", lwipError);
        return CHIP_ERROR_INTERNAL;
    }
    // DHCP may have completed before the Matter driver registered its callback.
    ConnectivityMgrImpl().OnConnectivityChanged(netif);

    return CHIP_NO_ERROR;
}

NetworkIterator * BflbEthernetDriver::GetNetworks()
{
    auto ret = new EthernetNetworkIterator();
    memset(ret->interfaceName, 0, sizeof(ret->interfaceName));
    struct netif * netif = deviceInterface_getNetif();
    if (netif != nullptr &&
        netifapi_netif_index_to_name(netif_get_index(netif), SafePointerCast<char *>(ret->interfaceName)) == ERR_OK &&
        ret->interfaceName[0] != 0)
    {
        ret->interfaceNameLen = NETIF_NAMESIZE;
    }
    else
    {
        ret->interfaceNameLen = 0;
    }
    return ret;
}

void BflbEthernetDriver::Shutdown()
{
    struct netif * netif = deviceInterface_getNetif();
    if (netif != nullptr)
    {
        const err_t lwipError = netifapi_netif_common(netif, remove_ethernet_netif_callback, nullptr);
        if (lwipError != ERR_OK)
        {
            ChipLogError(DeviceLayer, "Failed to remove Ethernet netif callback: %d", lwipError);
        }
    }
    PlatformMgr().RemoveEventHandler(EthernetNetworkEventHandler, 0);
}

} // namespace NetworkCommissioning
} // namespace DeviceLayer
} // namespace chip
