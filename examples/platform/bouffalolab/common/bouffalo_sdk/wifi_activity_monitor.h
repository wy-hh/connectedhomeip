/*
 *    Copyright (c) 2026 Bouffalo Lab.
 *    SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <atomic>
#include <cstdint>

namespace chip::app::Bflb {

class WifiActivityMonitor
{
public:
    enum class Activity : uint8_t
    {
        kUnicast,
        kMdns,
    };

    using ActivityCallback = void (*)(Activity activity, void * context);

    // Installs the SDK's global Wi-Fi transmit hook and Matter UDP endpoint
    // queue filter. The monitor and callback context must outlive the hooks.
    // Start replaces the currently installed hooks; call it only when this
    // application owns those hook slots.
    bool Start(ActivityCallback callback, void * context);

private:
    class MatterEndpointFilter;

    static void Notify(Activity activity);
    static void * WifiOutputHook(bool isSta, void * packet, void * arg);

    static std::atomic<WifiActivityMonitor *> sInstance;
    static MatterEndpointFilter sEndpointFilter;

    ActivityCallback mCallback = nullptr;
    void * mContext = nullptr;
    bool mStarted = false;
};

} // namespace chip::app::Bflb
