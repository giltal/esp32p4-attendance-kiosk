/*
 * Serial file access over the board's USB port (ESP32-P4 USB-Serial-JTAG, the
 * secondary console) — lets a PC read files from the SD card while the card is
 * locked inside the enclosure. Host side: tools/sdpull.py
 *
 *   ls <dir>    ->  @@LS <name> <size|DIR> ...  @@END
 *   get <path>  ->  @@BEGIN <size>  @@D <hex> ...  @@END <crc32>   (or @@ERR <msg>)
 *
 * Only paths under /sd are accepted; read-only.
 */
#include "serial_cmd.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static const char *TAG = "SERCMD";

#define CHUNK  64

static void out(const char *fmt, ...)
{
    char buf[CHUNK * 2 + 300];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(buf) - 1) n = sizeof(buf) - 1;
    usb_serial_jtag_write_bytes(buf, n, portMAX_DELAY);
}

static bool path_ok(const char *p)
{
    return strncmp(p, "/sd", 3) == 0 && (p[3] == '\0' || p[3] == '/') && !strstr(p, "..");
}

static void cmd_ls(const char *dir)
{
    if (!path_ok(dir)) { out("@@ERR bad path\n"); return; }
    DIR *d = opendir(dir);
    if (!d) { out("@@ERR cannot open %s\n", dir); return; }
    struct dirent *e;
    char full[520];
    while ((e = readdir(d)) != NULL) {
        snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0)         out("@@LS %s -1\n", e->d_name);
        else if (S_ISDIR(st.st_mode))     out("@@LS %s DIR\n", e->d_name);
        else                              out("@@LS %s %ld\n", e->d_name, (long)st.st_size);
    }
    closedir(d);
    out("@@END\n");
}

static void cmd_get(const char *path)
{
    if (!path_ok(path)) { out("@@ERR bad path\n"); return; }
    FILE *f = fopen(path, "rb");
    if (!f) { out("@@ERR cannot open %s\n", path); return; }
    struct stat st;
    long size = (stat(path, &st) == 0) ? (long)st.st_size : -1L;
    out("@@BEGIN %ld\n", size);

    uint8_t buf[CHUNK];
    char hex[CHUNK * 2 + 1];
    uint32_t crc = 0;
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        crc = esp_rom_crc32_le(crc, buf, n);
        for (size_t i = 0; i < n; i++) sprintf(hex + i * 2, "%02x", buf[i]);
        out("@@D %s\n", hex);
    }
    fclose(f);
    out("@@END %08lx\n", (unsigned long)crc);
}

static void serial_cmd_task(void *arg)
{
    char line[256];
    int len = 0;
    for (;;) {
        uint8_t c;
        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) != 1) continue;
        if (c != '\n' && c != '\r') {
            if (len < (int)sizeof(line) - 1) line[len++] = (char)c;
            continue;
        }
        if (len == 0) continue;
        line[len] = '\0';
        len = 0;

        /* keep log lines out of the transfer */
        esp_log_level_set("*", ESP_LOG_NONE);
        vTaskDelay(pdMS_TO_TICKS(50));
        out("\n");               /* start on a fresh line after any log output */
        if (strncmp(line, "ls ", 3) == 0)       cmd_ls(line + 3);
        else if (strncmp(line, "get ", 4) == 0) cmd_get(line + 4);
        else                                    out("@@ERR unknown command\n");
        esp_log_level_set("*", CONFIG_LOG_DEFAULT_LEVEL);
    }
}

void serial_cmd_start(void)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    if (!usb_serial_jtag_is_driver_installed() && usb_serial_jtag_driver_install(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "USB-Serial-JTAG driver install failed");
        return;
    }
    xTaskCreate(serial_cmd_task, "serial_cmd", 4096, NULL, 2, NULL);
    ESP_LOGI(TAG, "SD file access ready on the USB port (ls / get)");
}
