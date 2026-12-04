// Windows で PC のテストを組むための <arpa/inet.h> の代わり（microlink の ml_filter.c・ml_routes.c が inet_pton を使う）。
// ws2_32 とつなぐ
#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
