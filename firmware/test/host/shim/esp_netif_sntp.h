// PC のテストのための代わり（cron.c の SNTP）。時計が合ったことは、tools_test.c が sync_cb を呼んで知らせる。
// cron.c が使う POSIX の時刻の関数のうち、Windows（mingw）にないものもここで足す
#pragma once
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
#include "esp_err.h"

#define ESP_ERR_TIMEOUT 0x107

typedef struct { const char *server; void (*sync_cb)(struct timeval *tv); } esp_sntp_config_t;
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(name) {.server = (name)}
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *config);

#ifdef _WIN32
static inline int setenv(const char *name, const char *value, int overwrite) { (void)overwrite; return _putenv_s(name, value); }
#define tzset _tzset
#define localtime_r(t, tm) (localtime_s((tm), (t)), (tm))
#endif
