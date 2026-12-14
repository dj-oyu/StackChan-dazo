/* 英単語をカタカナの読みに置き換える処理（agent/components/tts_dict/en_kana.c）を確かめる。
 *
 *   en_kana_test <test/host/en_kana_test.tsv から --chunk 16 で作った辞書> [<本物の辞書（agent/voice_data/en_kana.bin）>]
 *
 * 辞書は agent/en_kana_pack.py が作る（塊ごとに raw deflate。塊の中は前の語と共通の頭を省く。本物は 256 語ずつ、
 * テスト用は塊の境目を試すため 16 語ずつ）。展開は test/host/inflate.zig。
 * 置き換えは読み上げの辞書を引く前に行う。1 文字の語と全部大文字の語（PC・API）は置き換えず、
 * 読み上げの辞書（全角の見出し語と、1 文字ずつの読み）に任せる。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "en_kana.h"

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { failed = 1; printf("NG: " __VA_ARGS__); printf("\n"); } } while (0)

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("開けない: %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n);
    if (!b || fread(b, 1, *n, f) != *n) { printf("読めない: %s\n", path); exit(1); }
    fclose(f);
    return b;
}

static void check_lookup(const en_kana_t *e, const char *word, const char *want) {
    char out[256];
    int n = en_kana_lookup(e, word, strlen(word), out, sizeof out);
    if (want) CHECK(n > 0 && strcmp(out, want) == 0, "引く: %s →「%s」（ほしいのは「%s」）", word, n > 0 ? out : "なし", want);
    else CHECK(n == 0, "引く: %s は辞書にないはずが「%s」", word, out);
}

static void check_convert(const en_kana_t *e, const char *in, const char *want) {
    char out[512];
    int n = en_kana_convert(e, in, out, sizeof out);
    CHECK(n >= 0 && strcmp(out, want) == 0 && (size_t)n == strlen(want),
          "置き換え:「%s」→「%s」（ほしいのは「%s」）", in, n >= 0 ? out : "失敗", want);
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: en_kana_test <テスト用の辞書> [<本物の辞書>]\n"); return 2; }
    size_t n;
    uint8_t *blob = slurp(argv[1], &n);
    static en_kana_buf_t buf, buf2;
    en_kana_t e;
    CHECK(en_kana_open(&e, blob, n, &buf) == 0, "テスト用の辞書を開けない");
    if (failed) return 1;
    CHECK(e.n_words == 45 && e.n_chunks == 3 && e.chunk_words == 16, "語・塊・塊の語の数: %u / %u / %u（ほしいのは 45 / 3 / 16）",
          e.n_words, e.n_chunks, e.chunk_words);

    /* 引く: 先頭・末尾・塊の先頭と末尾・塊の間・前後の外・語の頭だけ・長すぎる語。大文字でも引ける */
    check_lookup(&e, "actions", "アクションズ");
    check_lookup(&e, "zzz", "ズズズ");
    check_lookup(&e, "help", "ヘルプ");             /* 1 つ目の塊の末尾（16 語目） */
    check_lookup(&e, "hub", "ハブ");                /* 2 つ目の塊の先頭（17 語目） */
    check_lookup(&e, "image", "イマージュ");
    check_lookup(&e, "World", "ワールド");
    check_lookup(&e, "aaa", NULL);
    check_lookup(&e, "zzzz", NULL);
    check_lookup(&e, "hel", NULL);
    check_lookup(&e, "helloo", NULL);
    check_lookup(&e, "imagf", NULL);
    check_lookup(&e, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NULL);

    /* 置き換え */
    check_convert(&e, "GitHubにpushした", "ギットハブにプッシュした");          /* 語全体で引く */
    check_convert(&e, "helloWorld", "ハローワールド");                         /* 全体になければキャメルケースで分ける */
    check_convert(&e, "GitHubActions", "ギットハブアクションズ");               /* 分けると Git・Hub・Actions */
    check_convert(&e, "helloXYZ", "ハローXYZ");                                /* 分けた片が全部大文字ならそのまま */
    check_convert(&e, "XMLWriter", "XMLライター");                             /* 続く大文字の最後の 1 つの前でも分ける */
    check_convert(&e, "PCとAPIのtest", "PCとAPIのテスト");                     /* 全部大文字はそのまま */
    check_convert(&e, "GITとCAT", "GITとCAT");                                 /* 辞書にあっても全部大文字なら引かない */
    check_convert(&e, "helloCAT", "ハローCAT");                                /* 分けた片でも同じ */
    check_convert(&e, "a pen", "a ペン");                                       /* 1 文字はそのまま */
    check_convert(&e, "Hello, World! 3 cats", "ハロー, ワールド! 3 cats");     /* 辞書にない語はそのまま */
    /* 英字に挟まれた 1 桁の数字は英語で読み、その語の 1 文字・全部大文字の片は 1 字ずつ読む（辞書に足さない） */
    check_convert(&e, "k8s", "ケーエイトエス");
    check_convert(&e, "Y2Kと4k", "ワイツーケーと4k");                          /* 端の数字はそのまま */
    check_convert(&e, "log4shellとLog4J", "ログフォーシェルとログフォージェー");
    check_convert(&e, "ESP32とfile32とmp3", "ESP32とファイル32とmp3");         /* 2 桁以上・端の数字はそのまま */
    check_convert(&e, "log4shell32", "ログフォーシェル32");                     /* 同じ語の中でも 2 桁はそのまま */
    /* ' : 's は ' を抜いて引き（複数形と同じ音）、なければ + ズ。短縮は前の語の読みに音を足す。語の外の ' はそのまま */
    check_convert(&e, "user's", "ユーザーズ");
    check_convert(&e, "zoo's", "ズーズ");
    check_convert(&e, "URL's", "URLズ");                                       /* 全部大文字は引かない（urls はウルスと誤る） */
    check_convert(&e, "won't", "ウォント");
    check_convert(&e, "I'm", "Iム");
    check_convert(&e, "'hello'", "'ハロー'");
    check_convert(&e, "pen'xyz", "ペン'xyz");                                   /* 知らない短縮はそのまま */
    check_convert(&e, "漢字とかなだけ", "漢字とかなだけ");
    check_convert(&e, "", "");
    char small[8];
    CHECK(en_kana_convert(&e, "hello", small, sizeof small) < 0, "入りきらないのに置き換えた");

    /* 壊れた辞書は開かない: 塊の位置が辞書の外を指す・展開の長さが上限を超える・頭の語が領域の外・途中で切れている */
    uint8_t *bad = malloc(n);
    en_kana_t eb;
    uint32_t v = 0xFFFFFF00u;
    memcpy(bad, blob, n); memcpy(bad + 24 + 4, &v, 4);                     /* 2 つ目の塊の位置 */
    CHECK(en_kana_open(&eb, bad, n, &buf2) != 0, "塊の位置が外を指す辞書を開いた");
    v = EN_KANA_RAW_MAX + 1;
    memcpy(bad, blob, n); memcpy(bad + 16, &v, 4);
    CHECK(en_kana_open(&eb, bad, n, &buf2) != 0, "展開の長さが上限を超える辞書を開いた");
    v = 0xFFFF;
    memcpy(bad, blob, n); memcpy(bad + 24 + 4 * 4 + 4, &v, 4);             /* 2 つ目の頭の語の位置 */
    CHECK(en_kana_open(&eb, bad, n, &buf2) != 0, "頭の語の位置が外を指す辞書を開いた");
    CHECK(en_kana_open(&eb, blob, 12, &buf2) != 0, "途中で切れた辞書を開いた");

    /* 塊のデータが壊れていたら、その塊の語は「ない」（違う読みを返さない）。ほかの塊は読める。何度引いても同じ */
    memcpy(bad, blob, n);
    CHECK(en_kana_open(&eb, bad, n, &buf2) == 0, "壊す前の写しを開けない");
    if (!failed) {
        uint32_t c2;                                                        /* 3 つ目の塊の先頭（最終ブロック・予約の型） */
        memcpy(&c2, eb.offs + 8, 4);
        bad[(eb.data - bad) + c2] = 0xFF;
        char o[64];
        CHECK(en_kana_lookup(&eb, "actions", 7, o, sizeof o) > 0, "壊れていない塊が読めない");
        CHECK(en_kana_lookup(&eb, "zzz", 3, o, sizeof o) == 0, "壊れた塊から読みを返した");
        CHECK(buf2.chunk == UINT32_MAX, "展開に失敗したのに、塊 %u を持っていることになっている", buf2.chunk);
        CHECK(en_kana_lookup(&eb, "zoo", 3, o, sizeof o) == 0, "壊れた塊から 2 度目に読みを返した");
        CHECK(en_kana_lookup(&eb, "hub", 3, o, sizeof o) > 0, "壊れた塊のあと、ほかの塊が読めない");
    }

    /* 本物の辞書: 配布のデータと、上書きの表（agent/en_kana_extra.tsv） */
    if (argc > 2) {
        size_t rn;
        uint8_t *real = slurp(argv[2], &rn);
        en_kana_t r;
        CHECK(en_kana_open(&r, real, rn, &buf2) == 0 && r.n_words > 100000 && r.chunk_words == 256, "本物の辞書を開けない");
        check_lookup(&r, "github", "ギットハブ");
        check_lookup(&r, "image", "イメージ");      /* 上書き（配布のデータはイマージュ） */
        check_lookup(&r, "json", "ジェイソン");     /* 足した語 */
        check_convert(&r, "Claudeにpushしてupdateする", "クロードにプッシュしてアップデートする");
        check_convert(&r, "men's", "メンズ");
        check_convert(&r, "k8sとlog4shell", "ケーエイトエスとログフォーシェル");
        free(real);
    }
    printf("%s en_kana: テスト用 %u 語%s\n", failed ? "NG" : "ok", e.n_words, argc > 2 ? "・本物の辞書" : "");
    free(bad); free(blob);
    return failed;
}
