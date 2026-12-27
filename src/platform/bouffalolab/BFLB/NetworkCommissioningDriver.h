/*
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


#pragma once

#include <stdint.h>
#include <lwip/netif.h>

#ifdef __cplusplus
extern "C" {
#endif

struct netif * deviceInterface_getNetif(void);
int bflb_matter_wifi_saved_network_load(char * ssid, uint8_t * ssidLen, char * credentials, uint8_t * credentialsLen);
int bflb_matter_wifi_saved_network_store(const char * ssid, uint8_t ssidLen, const char * credentials,
                                         uint8_t credentialsLen);
int bflb_matter_wifi_saved_network_delete(void);

#if defined(BL602)
#include <stdint.h>
void wifi_event_handler(uint32_t code);
#else
#include <async_event.h>
void wifi_event_handler(async_input_event_t ev, void * priv);
#endif

#ifdef __cplusplus
}
#endif
