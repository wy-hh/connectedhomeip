#include <platform/internal/CHIPDeviceLayerInternal.h>
#include <platform/ConfigurationManager.h>
#include <platform/internal/GenericConfigurationManagerImpl.ipp>

#include <lib/core/CHIPVendorIdentifiers.hpp>
#include <platform/DiagnosticDataProvider.h>

#include <lib/support/CodeUtils.h>
#include <lib/support/logging/CHIPLogging.h>

extern "C" {
#if defined(BL602)
#include <bl602_mfg_efuse.h>
#else
#include <bflb_efuse.h>
#endif
}

namespace chip {
namespace DeviceLayer {

#if CHIP_DEVICE_CONFIG_ENABLE_WIFI
CHIP_ERROR ConfigurationManagerImpl::GetPrimaryWiFiMACAddress(uint8_t * buf)
{
#if defined(BL602)
    mfg_efuse_read_macaddr(buf, 1);
#else
    bflb_efuse_read_mac_address_opt(0, buf, 1);
#endif
    return CHIP_NO_ERROR;
}
#endif
} // namespace DeviceLayer
} // namespace chip
