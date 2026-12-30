# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/chb_net.c" "src/chb_net_scan.c" "src/chb_net_dns.c" "src/chb_net_mdns.c" "src/chb_net_improv.c"
         "src/chb_net_cfg.c" "src/chb_net_rules.c" "src/chb_net_emulator.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES chb_settings esp_wifi esp_netif esp_event esp_timer lwip log freertos esp_driver_uart
                  esp_driver_usb_serial_jtag vfs mdns esp_eth)
