#include "net_internal.h"

#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static TaskHandle_t s_task;
static volatile bool s_run;
static int s_sock = -1;

static size_t skip_name(const uint8_t *buf, size_t len, size_t pos)
{
    while (pos < len) {
        uint8_t n = buf[pos++];
        if (n == 0) return pos;
        if ((n & 0xC0) == 0xC0) return pos < len ? pos + 1 : 0;
        if (pos + n > len) return 0;
        pos += n;
    }
    return 0;
}

static void dns_task(void *arg)
{
    (void)arg;
    uint8_t in[512];
    uint8_t out[512];
    while (s_run) {
        struct sockaddr_in from;
        socklen_t fromlen = sizeof from;
        int n = recvfrom(s_sock, in, sizeof in, 0, (struct sockaddr *)&from, &fromlen);
        if (n < 12) continue;
        size_t qend = skip_name(in, (size_t)n, 12);
        if (!qend || qend + 4 > (size_t)n) continue;
        size_t question_len = qend + 4 - 12;
        if (question_len > 240) continue;
        memcpy(out, in, 12);
        out[2] = 0x81;
        out[3] = 0x80;
        out[4] = 0;
        out[5] = 1;
        memcpy(out + 12, in + 12, question_len);
        size_t pos = 12 + question_len;
        uint16_t qtype = (uint16_t)((in[qend] << 8) | in[qend + 1]);
        if (qtype == 1) {
            out[6] = 0;
            out[7] = 1;
            uint8_t ans[] = {0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x3C,
                             0x00, 0x04, 192, 168, 4, 1};
            memcpy(out + pos, ans, sizeof ans);
            pos += sizeof ans;
        } else {
            out[6] = 0;
            out[7] = 0;
        }
        sendto(s_sock, out, pos, 0, (struct sockaddr *)&from, fromlen);
    }
    s_sock = -1;
    vTaskDelete(NULL);
}

esp_err_t mira_captive_dns_start(void)
{
    if (s_task) return ESP_OK;
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_sock < 0) return ESP_FAIL;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(53);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s_sock, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(s_sock);
        s_sock = -1;
        return ESP_FAIL;
    }
    s_run = true;
    if (xTaskCreate(dns_task, "mira_dns", 3072, NULL, 4, &s_task) != pdPASS) {
        s_run = false;
        close(s_sock);
        s_sock = -1;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void mira_captive_dns_stop(void)
{
    if (!s_task) return;
    s_run = false;
    TaskHandle_t t = s_task;
    s_task = NULL;
    vTaskDelete(t);
    if (s_sock >= 0) {
        close(s_sock);
        s_sock = -1;
    }
}
