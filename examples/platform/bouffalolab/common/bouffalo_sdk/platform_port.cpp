/*
 *
 *    Copyright (c) 2020 Project CHIP Authors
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

#include <FreeRTOS.h>
#include <task.h>

#include <platform/CHIPDeviceConfig.h>

extern "C" {
#include <bflb_mtd.h>
#include <bl_sys.h>
#include <board.h>
#include <lfs_kv.h>
#if CHIP_DEVICE_CONFIG_ENABLE_WIFI || CHIP_DEVICE_CONFIG_ENABLE_ETHERNET
// lwIP is only linked into Wi-Fi / Ethernet builds (Thread-only builds use
// the OpenThread endpoints instead).
#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include <lwip/igmp.h>
#include <lwip/ethip6.h>
#include <lwip/prot/etharp.h>
#endif
#if CONFIG_ENABLE_CHIP_SHELL
#include <shell.h>
#endif
}
#include <plat.h>

extern "C" void __libc_init_array(void);
extern "C" void shell_init_with_task(struct bflb_device_s * shell);
extern "C" void app_pre_matter_init(void) __attribute__((weak));
extern "C" void app_pre_matter_init(void) {}

#if CHIP_DEVICE_CONFIG_ENABLE_WIFI || CHIP_DEVICE_CONFIG_ENABLE_ETHERNET
// The wl80211 netif is created without the multicast/IPv6 flags: the driver
// only sets them under the legacy CFG_IPV6 define, which the cmake build
// flow never defines. Without them Matter's mDNS multicast join hits the
// lwIP "attempt to join on non-IGMP netif" assertion and no IPv6
// link-local address is created. OR the flags in and start IGMP/IPv6 on
// every netif at app init, before the first multicast join (the netifs are
// created by the SDK SYSINIT flow, so they already exist here).
static void app_netif_multicast_setup(void)
{
    LOCK_TCPIP_CORE();

    for (struct netif * net_if = netif_list; net_if != NULL; net_if = net_if->next)
    {
        // Skip non-ethernet netifs (the lwIP loopback netif "lo" has
        // hwaddr_len 0): ethip6_output asserts on hwaddr_len != 6.
        if (net_if->hwaddr_len != ETHARP_HWADDR_LEN)
        {
            continue;
        }

        net_if->flags |= NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_UP;

#if LWIP_IGMP
        if (!(net_if->flags & NETIF_FLAG_IGMP))
        {
            net_if->flags |= NETIF_FLAG_IGMP;
            igmp_start(net_if);
        }
#endif
#if LWIP_IPV6
        if (!(net_if->flags & NETIF_FLAG_MLD6))
        {
            net_if->flags |= NETIF_FLAG_MLD6;
            net_if->output_ip6 = ethip6_output;
            netif_create_ip6_linklocal_address(net_if, 1);
        }
#endif
    }

    UNLOCK_TCPIP_CORE();
}
#endif // CHIP_DEVICE_CONFIG_ENABLE_WIFI || CHIP_DEVICE_CONFIG_ENABLE_ETHERNET

void platform_port_init(void)
{
    bl_sys_rstinfo_init();

#if !defined(CONFIG_SYSINIT)
    // SYSINIT owns board services when enabled; board_init() is only the
    // compatibility entry point for legacy SDK startup.
    board_init();
#endif
#if CONFIG_ENABLE_CHIP_SHELL
    struct bflb_device_s * uart0 = bflb_device_get_by_name("uart0");
    shell_init_with_task(uart0);
#endif
#if !defined(CONFIG_SYSINIT)
    // The partition table and MTD are initialized by SYSINIT on current SDKs.
    bflb_mtd_init();
#endif

#if CHIP_DEVICE_CONFIG_ENABLE_WIFI || CHIP_DEVICE_CONFIG_ENABLE_ETHERNET
    app_netif_multicast_setup();
#endif

    app_pre_matter_init();

    // Run global constructors once, after the SDK allocator and console exist.
    // The SDK's pre-main constructor wrapper is disabled for these examples.
    __libc_init_array();
}

#if CONFIG_ENABLE_CHIP_SHELL
// Dump every key/value pair in the lfs_kv store (the PSM partition), to see
// what fills the partition when littlefs reports "No more free space".
extern "C" int kvdump_cmd(int argc, char ** argv)
{
    (void) argc;
    (void) argv;
    lfs_kv_print();
    return 0;
}
SHELL_CMD_EXPORT_ALIAS(kvdump_cmd, kvdump, Dump the lfs_kv store keys.);
#endif

extern "C" void vAssertCalled(void)
{
    void * ra = (void *) __builtin_return_address(0);

    taskDISABLE_INTERRUPTS();
    if (xPortIsInsideInterrupt())
    {
        printf("vAssertCalled, ra = %p in ISR\r\n", (void *) ra);
    }
    else
    {
        TaskHandle_t currentTask = xTaskGetCurrentTaskHandle();
        const char * taskName    = currentTask != NULL ? pcTaskGetName(currentTask) : "<no current task>";
        printf("vAssertCalled, ra = %p in task %s\r\n", (void *) ra, taskName);
    }

    abort();

    while (true)
        ;
}

extern "C" void bflb_assert(void) __attribute__((weak, alias("vAssertCalled")));
