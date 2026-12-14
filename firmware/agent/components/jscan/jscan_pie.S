/* jscan の 1 段目の分類の PIE 版（docs/jscan-spec.md の 7.1・7.7。K1 と K2）。
 * 結果は jscan_cls.c のスカラー版と同じ。定数は jscan_pie_k（jscan_cls.c）。
 * ee.vld.128 は番地の下 4 ビットを黙って無視するので、p は 16 バイトに揃っていること。
 *
 * 比べた結果（0x00 か 0xFF が 16 個）を 16 ビットのマスクにする方法（PIE には movemask がない）:
 *   重み {0x80, 0x01, …} と AND を取ると、u16 のレーン j は 128 * (b[2j] + 2 * b[2j+1]) になる。
 *   これに 4^j を掛けて足す（ee.vmulas.u16.accx）と、ACCX は「マスク << 7」になる。 */

    .text

/* 比べた結果 \qs を、\ar に「マスク << 7」で取り出す。\qt は作業用（壊す）。q6 = 重み、q7 = 4^j */
    .macro MASK ar, qs, qt
    ee.andq          \qt, \qs, q6
    ee.zero.accx
    ee.vmulas.u16.accx \qt, q7
    rur.accx_0       \ar
    .endm

/* void jscan_cls_pie(const uint8_t *p, jscan_cls_t *out)
 * out = {q, bs, op, sep, ctrl} */
    .align 4
    .global jscan_cls_pie
    .type jscan_cls_pie, @function
jscan_cls_pie:
    entry   a1, 32
    movi    a5, jscan_pie_k
    ee.vld.128.ip q6, a5, 16          /* 重み */
    ee.vld.128.ip q7, a5, 16          /* 4^j。a5 は並べる字の表 */
    ee.vld.128.ip q0, a2, 0           /* 16 バイト */
    ee.vldbc.8.ip q1, a5, 1           /* " */
    ee.vcmp.eq.s8 q2, q0, q1          /* q2 = Q */
    ee.vldbc.8.ip q1, a5, 1           /* \ */
    ee.vcmp.eq.s8 q3, q0, q1          /* q3 = BS */
    ee.vldbc.8.ip q1, a5, 1           /* 0x20 */
    ee.orq        q1, q0, q1          /* c | 0x20: [ は {、] は } になる */
    ee.vldbc.8.ip q4, a5, 1           /* { */
    ee.vcmp.eq.s8 q4, q1, q4
    ee.vldbc.8.ip q5, a5, 1           /* } */
    ee.vcmp.eq.s8 q5, q1, q5
    ee.orq        q4, q4, q5
    ee.vldbc.8.ip q1, a5, 1           /* , */
    ee.vcmp.eq.s8 q5, q0, q1
    ee.orq        q4, q4, q5
    ee.vldbc.8.ip q1, a5, 1           /* : */
    ee.vcmp.eq.s8 q5, q0, q1
    ee.orq        q4, q4, q5          /* q4 = OP */
    ee.vldbc.8.ip q1, a5, 1           /* 0x80 */
    ee.xorq       q1, q0, q1          /* 符号を反転: 符号なしの比較を、符号付きの比較で行う */
    ee.vldbc.8.ip q5, a5, 1           /* 0xA0 = 0x20 ^ 0x80 */
    ee.vcmp.lt.s8 q5, q1, q5          /* q5 = CTRL（c < 0x20） */
    ee.vldbc.8.ip q0, a5, 1           /* 0xA1 = 0x21 ^ 0x80。元の 16 バイトはもう使わない */
    ee.vcmp.lt.s8 q1, q1, q0          /* q1 = c <= 0x20 */
    ee.orq        q1, q1, q4
    ee.orq        q1, q1, q2          /* q1 = SEP */
    MASK    a6, q2, q0
    srli    a6, a6, 7
    s32i    a6, a3, 0                 /* q */
    MASK    a6, q4, q0
    srli    a6, a6, 7
    s32i    a6, a3, 8                 /* op */
    MASK    a6, q1, q0
    srli    a6, a6, 7
    s32i    a6, a3, 12                /* sep */
    ee.orq        q1, q3, q5          /* 珍しい字（\ と制御文字）は、まとめて 1 回で見る（7.7 の (d)） */
    MASK    a6, q1, q0
    movi    a7, 0
    beqz    a6, 1f
    MASK    a7, q3, q0
    srli    a7, a7, 7
    MASK    a6, q5, q0
    srli    a6, a6, 7
1:
    s32i    a7, a3, 4                 /* bs */
    s32i    a6, a3, 16                /* ctrl（なければ 0） */
    retw
    .size jscan_cls_pie, . - jscan_cls_pie

/* uint32_t jscan_stop_pie(const uint8_t *p): " か \ か 0x20 未満（K2） */
    .align 4
    .global jscan_stop_pie
    .type jscan_stop_pie, @function
jscan_stop_pie:
    entry   a1, 32
    movi    a5, jscan_pie_k
    ee.vld.128.ip q6, a5, 16
    ee.vld.128.ip q7, a5, 16
    ee.vld.128.ip q0, a2, 0
    ee.vldbc.8.ip q1, a5, 1           /* " */
    ee.vcmp.eq.s8 q2, q0, q1
    ee.vldbc.8.ip q1, a5, 1           /* \ */
    ee.vcmp.eq.s8 q3, q0, q1
    ee.orq        q2, q2, q3
    addi    a5, a5, 5                 /* 0x80 へ */
    ee.vldbc.8.ip q1, a5, 1           /* 0x80 */
    ee.xorq       q1, q0, q1
    ee.vldbc.8.ip q3, a5, 1           /* 0xA0 */
    ee.vcmp.lt.s8 q3, q1, q3
    ee.orq        q2, q2, q3
    MASK    a2, q2, q0
    srli    a2, a2, 7
    retw
    .size jscan_stop_pie, . - jscan_stop_pie

/* uint32_t jscan_stop_scan_pie(const uint8_t *p, uint32_t n)
 * 止まる字を含む最初の 16 バイトの番号。なければ n。重みと 4^j は、繰り返しの外で 1 回だけ読む */
    .align 4
    .global jscan_stop_scan_pie
    .type jscan_stop_scan_pie, @function
jscan_stop_scan_pie:
    entry   a1, 32
    movi    a5, jscan_pie_k
    ee.vld.128.ip q6, a5, 16
    ee.vld.128.ip q7, a5, 16          /* a5 は並べる字の表 */
    movi    a4, 0                     /* 番号 */
    beqz    a3, 2f
1:
    ee.vld.128.ip q0, a2, 16
    mov     a6, a5
    ee.vldbc.8.ip q1, a6, 1           /* " */
    ee.vcmp.eq.s8 q2, q0, q1
    ee.vldbc.8.ip q1, a6, 1           /* \ */
    ee.vcmp.eq.s8 q3, q0, q1
    ee.orq        q2, q2, q3
    addi    a6, a6, 5
    ee.vldbc.8.ip q1, a6, 1           /* 0x80 */
    ee.xorq       q1, q0, q1
    ee.vldbc.8.ip q3, a6, 1           /* 0xA0 */
    ee.vcmp.lt.s8 q3, q1, q3
    ee.orq        q2, q2, q3
    MASK    a7, q2, q0
    bnez    a7, 2f
    addi    a4, a4, 1
    bltu    a4, a3, 1b
2:
    mov     a2, a4
    retw
    .size jscan_stop_scan_pie, . - jscan_stop_scan_pie
