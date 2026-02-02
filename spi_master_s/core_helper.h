#ifndef CORE_HELPER_H
#define CORE_HELPER_H

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"
#include "lwip/ip_addr.h"

/* ===================== CONFIG ===================== */

#define ESP32_IP "192.168.1.248"
#define ESP32_PORT 80

/* ===================== CORE0 → CORE1 SHARED STATE ===================== */

volatile uint8_t core1_led_state = 0;
volatile bool core1_led_dirty = false;

/* ===================== CORE1 INTERNAL STATE ===================== */

static uint8_t last_led_sent = 0xFF;
static struct tcp_pcb *led_pcb = NULL;
static char led_http_buf[256];

/* ===================== TCP CALLBACKS ===================== */

static err_t led_post_sent(void *arg, struct tcp_pcb *tpcb, u16_t len)
{
    LWIP_UNUSED_ARG(arg);
    LWIP_UNUSED_ARG(len);

    tcp_close(tpcb);
    led_pcb = NULL;
    return ERR_OK;
}

static err_t led_post_connected(void *arg, struct tcp_pcb *tpcb, err_t err)
{
    LWIP_UNUSED_ARG(arg);

    if (err != ERR_OK)
    {
        printf("ESP32 connect error: %d\n", err);
        tcp_abort(tpcb);
        led_pcb = NULL;
        return err;
    }

    tcp_sent(tpcb, led_post_sent);

    err_t werr = tcp_write(
        tpcb,
        led_http_buf,
        strlen(led_http_buf),
        TCP_WRITE_FLAG_COPY);

    if (werr != ERR_OK)
    {
        printf("tcp_write failed: %d\n", werr);
        tcp_abort(tpcb);
        led_pcb = NULL;
        return werr;
    }

    tcp_output(tpcb);
    return ERR_OK;
}

/* ===================== SEND LED STATE ===================== */

static void core1_send_led_state(uint8_t led)
{
    if (led == last_led_sent)
        return;

    ip_addr_t ip;
    if (!ipaddr_aton(ESP32_IP, &ip))
    {
        printf("Invalid ESP32 IP\n");
        return;
    }

    char json[32];
    int json_len = snprintf(json, sizeof(json), "{\"led\":%u}", led);

    int http_len = snprintf(
        led_http_buf,
        sizeof(led_http_buf),
        "POST /api/led HTTP/1.1\r\n"
        "Host: %s\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %d\r\n"
        "Connection: close\r\n"
        "\r\n"
        "%s",
        ESP32_IP,
        json_len,
        json);

    if (http_len <= 0 || http_len >= sizeof(led_http_buf))
    {
        printf("HTTP buffer overflow\n");
        return;
    }

    cyw43_arch_lwip_begin();

    led_pcb = tcp_new();
    if (!led_pcb)
    {
        cyw43_arch_lwip_end();
        printf("tcp_new failed\n");
        return;
    }

    err_t err = tcp_connect(led_pcb, &ip, ESP32_PORT, led_post_connected);
    if (err != ERR_OK)
    {
        printf("tcp_connect failed: %d\n", err);
        tcp_abort(led_pcb);
        led_pcb = NULL;
        cyw43_arch_lwip_end();
        return;
    }

    last_led_sent = led;
    cyw43_arch_lwip_end();
}

/* ===================== CORE1 MAIN ===================== */

void core1_main(void)
{
    if (cyw43_arch_init())
    {
        printf("WiFi init failed\n");
        return;
    }

    cyw43_arch_enable_sta_mode();
    printf("Connecting to WiFi...\n");

    if (cyw43_arch_wifi_connect_timeout_ms(
            WIFI_SSID,
            WIFI_PASSWORD,
            CYW43_AUTH_WPA2_AES_PSK,
            30000))
    {
        printf("WiFi connect failed\n");
        return;
    }

    printf("WiFi connected\n");
    printf("IP: %s\n",
           ip4addr_ntoa(netif_ip4_addr(netif_default)));

    /* Web server setup */
    struct tcp_pcb *pcb = tcp_new();
    tcp_bind(pcb, IP_ADDR_ANY, 80);
    pcb = tcp_listen(pcb);
    tcp_accept(pcb, accept_callback);

    printf("Web server running at http://%s\n",
           ip4addr_ntoa(netif_ip4_addr(netif_default)));
    printf("MASTER READY\n");

    while (true)
    {
        cyw43_arch_poll();

        if (core1_led_dirty)
        {
            uint8_t led = core1_led_state;
            core1_led_dirty = false;
            core1_send_led_state(led);
        }

        sleep_ms(2);
    }
}

#endif
