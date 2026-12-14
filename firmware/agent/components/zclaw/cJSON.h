// にせの cJSON（docs/zclaw-boundary.md の 4 章）。zclaw のソースにだけ見せる。本物の cJSON はファームに入れない。
// あるのは、残した zclaw のファイル（agent.c・cron.c・tools_cron.c・tools_memory.c・agent_commands.c）が使う関数だけ。
// 上流がほかの関数を使い始めたら、ビルドが止まる。PC のテストは test/host/cjson_test.c（同じ操作を本物にもさせて比べる）
//
// 確保の決まり（4.1）: malloc・free は使わない。節も文字列も、起動のときからある決まった大きさの置き場
// （ZC_CJSON_ARENA バイト。実機は PSRAM）から前から順に切り出す。
//   - 根（CreateObject・CreateArray・ParseWithLength が返した節）の数を数える。最後の根が Delete されたら、置き場を空に戻す。
//     それまでは、Delete しても場所は戻らない。ほかの節に付けた根（AddItemToArray）は、根でなくなる
//   - 置き場が足りないときは、本物の確保の失敗と同じに NULL（AddItemToArray は false）を返す
//   - PrintUnformatted の結果も置き場の中にある。free ではなく cJSON_free に渡す（何もしない）。根が全部消えるまで読める
//   - 鍵はかけていない。使うのは zclaw のエージェントのタスクだけ
// 本物との違い:
//   - 読むのは jscan。ParseWithLength は本文を写さない。本文は、根を Delete するまで動かさない。置き場は jscan の決まり
//     （jscan-spec 4.7。16 バイト揃え）に従う。厳密な JSON だけを通し、深さは JS_MAX_DEPTH（32）まで
//   - 読んだ配列とオブジェクトは範囲だけ覚える。子の節は GetObjectItem で引かれたときに作る（引くたびに新しい節）
//   - 文字列の中の \u0000 と片方だけのサロゲートは U+FFFD になる（jscan-spec 4.3。本物は文書ごと断る）
#pragma once
#include <stddef.h>

// いちばん使うのは cron_list。16 件・action 255 バイト・タイムゾーン 63 バイトで、PC（節が 80 バイト）では 23,352 バイトと測った
#define ZC_CJSON_ARENA 32768

#define cJSON_Invalid (0)
#define cJSON_False (1 << 0)
#define cJSON_True (1 << 1)
#define cJSON_NULL (1 << 2)
#define cJSON_Number (1 << 3)
#define cJSON_String (1 << 4)
#define cJSON_Array (1 << 5)
#define cJSON_Object (1 << 6)

typedef int cJSON_bool;

typedef struct cJSON {   // 本物と同じ並び。src と src_n だけ足した
    struct cJSON *next, *prev, *child;   // 最初の子の prev は、最後の子
    int type;
    char *valuestring;   // エスケープを直した文字列
    int valueint;        // 本物と同じに、0 の方へ切り捨て、int の範囲で止める
    double valuedouble;
    char *string;        // オブジェクトの中での名前
    const char *src;     // まだ読んでいない配列・オブジェクトの、本文の中の範囲
    unsigned src_n;
} cJSON;

cJSON *cJSON_ParseWithLength(const char *value, size_t buffer_length);
void cJSON_Delete(cJSON *item);
cJSON *cJSON_GetObjectItem(const cJSON *object, const char *string);   // 大文字小文字を区別しない
cJSON_bool cJSON_IsString(const cJSON *item);
cJSON_bool cJSON_IsNumber(const cJSON *item);
cJSON *cJSON_CreateObject(void);
cJSON *cJSON_CreateArray(void);
cJSON *cJSON_AddStringToObject(cJSON *object, const char *name, const char *string);
cJSON *cJSON_AddNumberToObject(cJSON *object, const char *name, double number);
cJSON *cJSON_AddBoolToObject(cJSON *object, const char *name, cJSON_bool boolean);
cJSON_bool cJSON_AddItemToArray(cJSON *array, cJSON *item);
char *cJSON_PrintUnformatted(const cJSON *item);
void cJSON_free(void *object);
