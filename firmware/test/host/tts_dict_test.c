/* 読み上げの辞書引きの前処理と、詰め直した辞書を確かめる。
 *
 *   tts_dict_test <英単語のテスト用の辞書>                                # 前処理だけ
 *   tts_dict_test <英単語のテスト用の辞書> <配布の辞書> <agent/tts_dict_pack.py で詰め直した辞書>   # 辞書も
 *
 * 前処理: 辞書は Open JTalk の辞書から作られていて、見出し語の英数字は全角しかない。半角のまま引くと
 * 英単語に読みが付かず、音から消える。引く前に Open JTalk の text2mecab で全角に直す（半角カナも直す）。
 * その前に、英単語をカタカナの読みに置き換える（en_kana）。順番は tts_text_prep が決めていて、逆にはできない。
 *
 * 詰め直した辞書は、レコードが rec5（5 B）で、値プールが poolz（128 エントリごとの raw deflate）。
 * 読むのは sanoTTS-jp の jdict.c（patches/sanotts.patch を当てたもの）。展開は PC では Zig の deflate、
 * 本体では ROM の tinfl（agent/components/tts_dict）。
 * 全エントリで、接続（lc / rc / wcost）と素性の文字列（値プールから組み立てる）が配布の辞書と一致しなければならない。
 * 素性は、順に読む場合（同じ塊を使い回す）と、飛び飛びに読む場合（毎回ほかの塊を展開する）の両方で比べる。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "en_kana.h"
#include "jdict.h"
#include "text2mecab.h"
#include "tts_text.h"

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { failed = 1; printf("NG: " __VA_ARGS__); printf("\n"); } } while (0)

static void check_fullwidth(const char *in, const char *want) {
    char out[256];
    CHECK(text2mecab(out, sizeof out, in) == TEXT2MECAB_RESULT_SUCCESS && strcmp(out, want) == 0,
          "全角に直す: 「%s」→「%s」（ほしいのは「%s」）", in, out, want);
}

/* 前処理の全体（tts_text_prep）: 英単語を読みに置き換えてから、残りを全角に直す。逆の順だと英単語が全角になって
 * 英単語の辞書（半角で引く）に当たらず、全部 1 字ずつ読まれる */
static en_kana_t ek;
static void check_prep(const en_kana_t *e, const char *in, const char *want) {
    char tmp[256], out[256];
    int r = tts_text_prep(e, in, tmp, sizeof tmp, out, sizeof out);
    CHECK(r == 0 && strcmp(out, want) == 0, "前処理: 「%s」→「%s」（ほしいのは「%s」）", in, r == 0 ? out : "失敗", want);
}

/* 文を前処理して辞書で解析し、トークンの読み（素性の 9 列目）をつないで返す。読みのないトークンは「?」 */
static void reading_of(const jdict_t *d, const char *text, char *out, size_t out_n) {
    static uint8_t arena[1 << 18];
    char tmp[512], norm[512];
    uint8_t key[1024];
    size_t kn = sizeof key, o = 0;
    jdict_token_t tok[64];
    out[0] = 0;
    if (tts_text_prep(&ek, text, tmp, sizeof tmp, norm, sizeof norm) != 0
        || jdict_encode_key(d, (const uint8_t *)norm, strlen(norm), key, &kn) != 0) return;
    int nt = jdict_analyze(d, key, kn, arena, sizeof arena, tok, 64);
    for (int i = 0; i < nt; i++) {
        char surf[256], feat[1024];
        jdict_key_to_utf8(d, key, tok[i].begin, tok[i].end, surf, sizeof surf);
        int r = (tok[i].entry & JDICT_UNKNOWN_FLAG) ? jdict_unk_guess(d, tok[i].entry, surf, feat, sizeof feat)
                                                    : jdict_entry_feature(d, tok[i].entry, surf, feat, sizeof feat);
        const char *p = feat;
        for (int col = 0; r > 0 && col < 8 && p; col++) p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL;
        size_t l = (r > 0 && p) ? strcspn(p, ",") : 0;
        if (l == 0) { p = "?"; l = 1; }
        if (o + l + 1 < out_n) { memcpy(out + o, p, l); o += l; out[o] = 0; }
    }
}

static void check_reading(const jdict_t *d, const char *text, const char *want) {
    char got[512];
    reading_of(d, text, got, sizeof got);
    CHECK(strcmp(got, want) == 0, "読み: 「%s」→「%s」（ほしいのは「%s」）", text, got, want);
}

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("開けない: %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n);
    if (!b || fread(b, 1, *n, f) != *n) { printf("読めない: %s\n", path); exit(1); }
    fclose(f);
    return b;
}

/* 素性を全エントリで比べ、食い違った数を返す。step は読む順（1 なら順に、大きい素数なら飛び飛び） */
static long cmp_feature(const jdict_t *a, const jdict_t *b, uint32_t step) {
    long bad = 0;
    char fa[1024], fb[1024];
    for (uint32_t k = 0, i = 0; k < a->n_entries; k++, i = (uint32_t)(((uint64_t)i + step) % a->n_entries)) {
        int na = jdict_entry_feature(a, i, "x", fa, sizeof fa);
        int nb = jdict_entry_feature(b, i, "x", fb, sizeof fb);
        if (na <= 0 || na != nb || memcmp(fa, fb, (size_t)na) != 0) bad++;
    }
    return bad;
}

int main(int argc, char **argv) {
    /* 半角の英数字・記号・カナを全角に直す。漢字・かな・全角はそのまま。改行などの制御文字は消える */
    check_fullwidth("PCを買った", "ＰＣを買った");
    check_fullwidth("Windows 11!", "Ｗｉｎｄｏｗｓ　１１！");
    check_fullwidth("ｶﾞｷﾞｸﾞｰ", "ガギグー");
    check_fullwidth("全角ＡＢＣとかな", "全角ＡＢＣとかな");
    check_fullwidth("改行\nも", "改行も");
    if (argc < 2) { printf("usage: tts_dict_test <英単語のテスト用の辞書> [<配布の辞書> <詰め直した辞書>]\n"); return 2; }

    /* 英単語の置き換えが先、全角が後。1 文字・全部大文字・辞書にない語は全角になって、読み上げの辞書が読む */
    size_t ne;
    uint8_t *re = slurp(argv[1], &ne);
    static en_kana_buf_t ebuf;
    CHECK(en_kana_open(&ek, re, ne, &ebuf) == 0, "英単語のテスト用の辞書を開けない");
    check_prep(&ek, "GitHubにpushしたPC", "ギットハブにプッシュしたＰＣ");
    check_prep(&ek, "Hello, World! 3 cats", "ハロー，　ワールド！　３　ｃａｔｓ");
    check_prep(&ek, "a penとｶﾞｷﾞ", "ａ　ペンとガギ");
    check_prep(NULL, "pushした", "ｐｕｓｈした");                 /* 英単語の辞書がない（区画が空）なら全角にするだけ */
    char tmp[8], small[256];
    CHECK(tts_text_prep(&ek, "update the world", tmp, sizeof tmp, small, sizeof small) < 0, "途中の置き場に入りきらないのに続けた");
    CHECK(tts_text_prep(&ek, "update", small, sizeof small, tmp, sizeof tmp) < 0, "出力に入りきらないのに続けた");
    if (argc < 4) {
        printf("%s 前処理（辞書は試していない）\n", failed ? "NG" : "ok");
        return failed;
    }
    size_t na, nb;
    uint8_t *ra = slurp(argv[2], &na), *rb = slurp(argv[3], &nb);
    jdict_t a, b;
    static jdict_poolbuf_t buf;
    CHECK(jdict_open(&a, ra, na) == 0, "配布の辞書を開けない");
    CHECK(jdict_open(&b, rb, nb) == 0, "詰め直した辞書を開けない");
    if (failed) return 1;

    /* 形が本当に違うこと（同じ形どうしなら、下の突き合わせは何も確かめない） */
    CHECK(!a.rec5 && a.pool && !a.poolz, "配布の辞書が records と pool の形でない");
    CHECK(b.rec5 && !b.pool && b.poolz && b.poolz_blocks > 1, "詰め直した辞書が rec5 と poolz の形でない");
    CHECK(a.n_entries == b.n_entries && a.n_entries > 0, "エントリの数が違う: %u と %u", a.n_entries, b.n_entries);
    CHECK(a.pool_len == b.pool_len, "値プールの長さが違う: %u と %u", a.pool_len, b.pool_len);
    if (failed) return 1;

    /* 展開先を渡す前は、素性を作れずに断る（落ちない） */
    char out[1024];
    CHECK(jdict_entry_feature(&b, 0, "x", out, sizeof out) < 0, "展開先がないのに素性を返した");
    jdict_set_poolbuf(&b, &buf);

    long bad = 0;
    for (uint32_t i = 0; i < a.n_entries; i++) {
        uint16_t la, ra2, lb, rb2; int16_t wa, wb;
        jdict_entry_conn(&a, i, &la, &ra2, &wa);
        jdict_entry_conn(&b, i, &lb, &rb2, &wb);
        bad += la != lb || ra2 != rb2 || wa != wb;
    }
    CHECK(bad == 0, "接続が %ld 件食い違った", bad);
    CHECK((bad = cmp_feature(&a, &b, 1)) == 0, "順に読んだ素性が %ld 件食い違った", bad);
    CHECK((bad = cmp_feature(&a, &b, 7919)) == 0, "飛び飛びに読んだ素性が %ld 件食い違った", bad);

    /* 半角で書いた英単語にも、全角の見出し語の読みが付く。辞書にない語は 1 文字ずつ読む */
    check_reading(&b, "PCを買った", "ピーシーヲカッタ");
    check_reading(&b, "Windowsで動く", "ウィンドウズデウゴク");
    check_reading(&b, "Claude", "シーエルエイユーディーイー");    /* テスト用の英単語の辞書にない */
    check_reading(&b, "GitHubにpushした", "ギットハブニプッシュシタ");
    check_reading(&b, "k8sとy2k", "ケーエイトエストワイツーケー");   /* 全角の ｓ を「セカンド」と読ませない */

    /* 塊が壊れていたら、違う読みを返さずに断る（展開の長さが合わない） */
    uint8_t *bad_blob = malloc(nb);
    memcpy(bad_blob, rb, nb);
    jdict_t c;
    CHECK(jdict_open(&c, bad_blob, nb) == 0, "壊す前の写しを開けない");
    if (!failed) {
        uint32_t at;                                   /* 最後の塊の先頭を壊す */
        memcpy(&at, c.poolz_idx + 4u * (c.poolz_blocks - 1), 4);
        bad_blob[(size_t)(c.poolz_data - bad_blob) + at] ^= 0xFF;
        jdict_set_poolbuf(&c, &buf);
        CHECK(jdict_entry_feature(&c, c.n_entries - 1, "x", out, sizeof out) < 0, "壊れた塊から素性を作った");
        CHECK(jdict_entry_feature(&c, 0, "x", out, sizeof out) > 0, "壊れていない塊まで読めなくなった");
    }

    /* 塊の位置の表が前後していたら、開くときに断る */
    memcpy(bad_blob, rb, nb);
    if (jdict_open(&c, bad_blob, nb) == 0) {
        uint32_t v = 0xFFFFFFF0u;                      /* 2 つ目の塊の位置を、データの外にする */
        memcpy(bad_blob + (c.poolz_idx - bad_blob) + 4, &v, 4);
        CHECK(jdict_open(&c, bad_blob, nb) < 0, "壊れた塊の表を開いた");
    }

    printf("%s tts_dict: %u entries / %u 塊%s\n", failed ? "NG" : "ok", a.n_entries, b.poolz_blocks,
           failed ? "" : "（素性・接続とも配布の辞書と一致）");
    free(bad_blob); free(ra); free(rb); free(re);
    return failed;
}
