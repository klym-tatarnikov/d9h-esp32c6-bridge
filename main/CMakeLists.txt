idf_component_register(
    SRCS main.c tp_parse.c bthome.c d9h_link.c settings.c wifi_mgr.c dns_server.c
         web.c ota.c status.c mqtt_pub.c ble_bthome.c zigbee_ep.c ntp.c
    INCLUDE_DIRS .
    EMBED_TXTFILES www/index.html www/screen.js www/screen_data.js
    REQUIRES driver nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_timer
             app_update esp_partition mqtt json bt mbedtls
)
