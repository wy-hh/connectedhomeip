/*
 *    Copyright (c) 2026 Bouffalo Lab.
 *    SPDX-License-Identifier: Apache-2.0
 */

#include "wifi_activity_monitor.h"

#include <inet/EndpointQueueFilter.h>
#include <inet/UDPEndPointImplLwIP.h>
#include <inet/IPPacketInfo.h>
#include <system/SystemPacketBuffer.h>

extern "C" {
#include <lwip/def.h>
#include <lwip/ip_addr.h>
#include <lwip/pbuf.h>
#include <lwip/prot/ethernet.h>
#include <lwip/prot/ip.h>
#include <lwip/prot/ip4.h>
#include <lwip/prot/ip6.h>
#include <lwip/prot/udp.h>
#include <wifi_pkt_hooks.h>
}

namespace chip::app::Bflb {
namespace {

constexpr uint16_t kMatterPort = 5540;
constexpr uint16_t kMdnsPort = 5353;
constexpr ip_addr_t kMdnsIpv4Address = IPADDR4_INIT_BYTES(224, 0, 0, 251);
constexpr ip_addr_t kMdnsIpv6Address = IPADDR6_INIT_HOST(0xFF020000, 0, 0, 0xFB);

bool IsMdnsPacket(const pbuf * packet, uint16_t etherType)
{
    constexpr u16_t kIpHeaderOffset = sizeof(eth_hdr);
    udp_hdr udpHeader;

    if (etherType == ETHTYPE_IP) {
        ip_hdr ipHeader;
        if (pbuf_copy_partial(packet, &ipHeader, sizeof(ipHeader), kIpHeaderOffset) != sizeof(ipHeader) ||
            IPH_V(&ipHeader) != 4 || IPH_PROTO(&ipHeader) != IP_PROTO_UDP) {
            return false;
        }

        const u8_t ipHeaderLength = IPH_HL_BYTES(&ipHeader);
        if (ipHeaderLength < sizeof(ip_hdr) || ipHeaderLength > IP_HLEN_MAX ||
            pbuf_copy_partial(packet, &udpHeader, sizeof(udpHeader), kIpHeaderOffset + ipHeaderLength) != sizeof(udpHeader)) {
            return false;
        }

        return ip4_addr_cmp(&ipHeader.dest, ip_2_ip4(&kMdnsIpv4Address)) && lwip_ntohs(udpHeader.dest) == kMdnsPort;
    }

    if (etherType == ETHTYPE_IPV6) {
        ip6_hdr ipHeader;
        if (pbuf_copy_partial(packet, &ipHeader, sizeof(ipHeader), kIpHeaderOffset) != sizeof(ipHeader) ||
            IP6H_V(&ipHeader) != 6 || IP6H_NEXTH(&ipHeader) != IP6_NEXTH_UDP ||
            pbuf_copy_partial(packet, &udpHeader, sizeof(udpHeader), kIpHeaderOffset + sizeof(ip6_hdr)) != sizeof(udpHeader)) {
            return false;
        }

        return ip6_addr_cmp_packed(ip_2_ip6(&kMdnsIpv6Address), &ipHeader.dest, IP6_NO_ZONE) &&
            lwip_ntohs(udpHeader.dest) == kMdnsPort;
    }

    return false;
}

bool IsUnicastEthernetDestination(const eth_addr & destination)
{
    return (destination.addr[0] & 0x01U) == 0;
}

} // namespace

class WifiActivityMonitor::MatterEndpointFilter final : public chip::Inet::EndpointQueueFilter
{
public:
    FilterOutcome FilterBeforeEnqueue(const void * endpoint, const chip::Inet::IPPacketInfo & packetInfo,
                                      const chip::System::PacketBufferHandle & packetPayload) override
    {
        (void) endpoint;
        (void) packetPayload;

        if (packetInfo.DestPort == kMdnsPort && packetInfo.DestAddress.IsMulticast()) {
            Notify(Activity::kMdns);
        } else if (!packetInfo.DestAddress.IsMulticast() &&
                   (packetInfo.DestPort == kMatterPort || packetInfo.SrcPort == kMatterPort)) {
            Notify(Activity::kUnicast);
        }
        return FilterOutcome::kAllowPacket;
    }
};

std::atomic<WifiActivityMonitor *> WifiActivityMonitor::sInstance{ nullptr };
WifiActivityMonitor::MatterEndpointFilter WifiActivityMonitor::sEndpointFilter;

bool WifiActivityMonitor::Start(ActivityCallback callback, void * context)
{
    if (callback == nullptr || (mStarted && (mCallback != callback || mContext != context))) {
        return false;
    }
    if (mStarted) {
        return true;
    }
    WifiActivityMonitor * currentInstance = sInstance.load(std::memory_order_acquire);
    if (currentInstance != nullptr && currentInstance != this) {
        return false;
    }

    mCallback = callback;
    mContext = context;
    sInstance.store(this, std::memory_order_release);

    chip::Inet::UDPEndPointImpl::SetQueueFilter(&sEndpointFilter);
    bl_pkt_eth_output_hook_register(WifiOutputHook, nullptr);
    mStarted = true;
    return true;
}

void WifiActivityMonitor::Notify(Activity activity)
{
    WifiActivityMonitor * instance = sInstance.load(std::memory_order_acquire);
    if (instance != nullptr && instance->mCallback != nullptr) {
        instance->mCallback(activity, instance->mContext);
    }
}

void * WifiActivityMonitor::WifiOutputHook(bool isSta, void * packet, void * arg)
{
    (void) isSta;
    (void) arg;

    const pbuf * packetBuffer = static_cast<const pbuf *>(packet);
    eth_hdr header;
    if (packetBuffer == nullptr || pbuf_copy_partial(packetBuffer, &header, sizeof(header), 0) != sizeof(header)) {
        return packet;
    }

    const uint16_t etherType = lwip_ntohs(header.type);
    if (etherType == ETHTYPE_IP || etherType == ETHTYPE_IPV6) {
        if (IsMdnsPacket(packetBuffer, etherType)) {
            Notify(Activity::kMdns);
        } else if (IsUnicastEthernetDestination(header.dest)) {
            Notify(Activity::kUnicast);
        }
    }
    return packet;
}

} // namespace chip::app::Bflb
