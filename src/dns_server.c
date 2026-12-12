#include "dns_server.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "config.h"

static const char *TAG = "dns";

#define DNS_PORT     53
#define DNS_BUF_SIZE 512
#define DNS_ANSWER   16   // Länge eines A-Records mit Namenszeiger

static void dns_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "Socket fehlgeschlagen");
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in addr = {
        .sin_family      = AF_INET,
        .sin_port        = htons(DNS_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "Bind auf Port 53 fehlgeschlagen");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    const uint32_t ap_ip = inet_addr(WIFI_AP_IP_STR); // Netzwerk-Byte-Reihenfolge
    uint8_t buf[DNS_BUF_SIZE];

    while (1) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int len = recvfrom(sock, buf, sizeof(buf) - DNS_ANSWER, 0,
                           (struct sockaddr *)&from, &from_len);
        if (len < 12) {
            continue;
        }
        // Nur Anfragen (QR = 0), Standard-Query, mindestens eine Frage
        if ((buf[2] & 0x80) || ((buf[2] >> 3) & 0x0F) != 0) {
            continue;
        }
        if (((buf[4] << 8) | buf[5]) < 1) {
            continue;
        }

        // Erste Frage überspringen: Name (Labels) + QTYPE + QCLASS
        int p = 12;
        while (p < len && buf[p] != 0) {
            if (buf[p] & 0xC0) { // Kompression in Anfragen: nicht unterstützt
                p = len;
                break;
            }
            p += buf[p] + 1;
        }
        if (p + 5 > len) {
            continue;
        }
        p++; // Null-Label
        uint16_t qtype = (buf[p] << 8) | buf[p + 1];
        p += 4;

#if CAPTIVE_DEBUG
        {
            char name[96];
            size_t o = 0;
            for (int q = 12; q < p - 5 && buf[q] != 0 && o < sizeof(name) - 1; q += buf[q] + 1) {
                for (int k = 1; k <= buf[q] && o < sizeof(name) - 2; k++) {
                    name[o++] = buf[q + k];
                }
                name[o++] = '.';
            }
            name[o ? o - 1 : 0] = '\0';
            ESP_LOGI(TAG, "Anfrage von " IPSTR ": %s (Typ %u)",
                     IP2STR((esp_ip4_addr_t *)&from.sin_addr.s_addr), name, qtype);
        }
#endif

        // Antwort: Header anpassen, nur die erste Frage behalten
        buf[2] = 0x84 | (buf[2] & 0x01); // QR, AA, RD übernehmen
        buf[3] = 0x80;                   // RA, RCODE 0
        buf[4] = 0; buf[5] = 1;          // QDCOUNT
        buf[6] = 0; buf[7] = 0;          // ANCOUNT
        buf[8] = 0; buf[9] = 0;          // NSCOUNT
        buf[10] = 0; buf[11] = 0;        // ARCOUNT

        int out_len = p;
        if (qtype == 1 /* A */ || qtype == 255 /* ANY */) {
            buf[7] = 1;
            uint8_t *a = &buf[p];
            a[0] = 0xC0; a[1] = 0x0C;            // Zeiger auf Namen in der Frage
            a[2] = 0x00; a[3] = 0x01;            // TYPE A
            a[4] = 0x00; a[5] = 0x01;            // CLASS IN
            a[6] = 0; a[7] = 0; a[8] = 0; a[9] = 60; // TTL 60 s
            a[10] = 0x00; a[11] = 0x04;          // RDLENGTH
            memcpy(&a[12], &ap_ip, 4);
            out_len += DNS_ANSWER;
        }
        sendto(sock, buf, out_len, 0, (struct sockaddr *)&from, from_len);
    }
}

esp_err_t dns_server_start(void)
{
    BaseType_t ok = xTaskCreate(dns_task, "dns", 3072, NULL, 4, NULL);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "Task");
    return ESP_OK;
}
