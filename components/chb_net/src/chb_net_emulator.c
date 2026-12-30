// SPDX-License-Identifier: GPL-3.0-or-later
//
// The network of the emulator build: QEMU's Ethernet in the place of the
// station, always on a network. A board's firmware has none of this.

#include "chb_net_priv.h"
#include "sdkconfig.h"

#if CONFIG_ETH_USE_OPENETH

#include <string.h>

#include "esp_eth.h"
#include "esp_eth_mac_openeth.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"

static esp_eth_handle_t s_eth;

static void on_address(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    g_net.linked = true;
    strlcpy(g_net.join_ssid, "QEMU", sizeof(g_net.join_ssid));
    net_got_address(data);
}

void net_emulator_init(void)
{
    eth_mac_config_t mc = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t pc = ETH_PHY_DEFAULT_CONFIG();
    pc.phy_addr = 1;
    pc.reset_gpio_num = -1;
    pc.autonego_timeout_ms = 100;
    esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(esp_eth_mac_new_openeth(&mc), esp_eth_phy_new_generic(&pc));
    ESP_ERROR_CHECK(esp_eth_driver_install(&cfg, &s_eth));
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_ETH);
    esp_eth_ioctl(s_eth, ETH_CMD_S_MAC_ADDR, mac);
    const esp_netif_config_t nc = ESP_NETIF_DEFAULT_ETH();
    g_net.sta = esp_netif_new(&nc);
    ESP_ERROR_CHECK(esp_netif_attach(g_net.sta, esp_eth_new_netif_glue(s_eth)));
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_address, NULL);
}

void net_emulator_start(void)
{
    ESP_ERROR_CHECK(esp_eth_start(s_eth));
}

#endif
