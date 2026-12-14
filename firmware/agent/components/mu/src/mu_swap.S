#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if SOC_CPU_HAS_PIE

    .section .iram1.mu_swap, "ax"
    .align 4

/* void lvp_swap(uint32_t *p, const uint32_t *mask, int n)
 * Swaps the two bytes of each pixel, n >= 1 blocks of 8 pixels; mask points
 * at 0x00FF00FF. (x & m) << 8 | (x >> 8) & m, four words at a time. */
    .global lvp_swap
    .type lvp_swap, @function
lvp_swap:
    esp.vldbc.32.ip q1, a1, 0
    li              a4, 8
    esp.movx.w.sar  a4
    esp.lp.setup    0, a2, 1f
    esp.vld.128.ip  q0, a0, 0
    esp.vsr.u32     q2, q0
    esp.andq        q2, q2, q1
    esp.andq        q3, q0, q1
    esp.vsl.32      q3, q3
    esp.orq         q2, q2, q3
1:  esp.vst.128.ip  q2, a0, 16
    ret
    .size lvp_swap, .-lvp_swap

#endif /* SOC_CPU_HAS_PIE */

#if CONFIG_IDF_TARGET_ESP32S3
/* The same on the S3's vector unit (EE). Windowed ABI: p in a2, mask in a3,
 * n in a4. */
    .section .iram1.mu_swap, "ax"
    .align 4
    .global lvp_swap
    .type lvp_swap, @function
lvp_swap:
    entry           a1, 16
    ee.vldbc.32     q1, a3
    movi            a5, 8
    wsr.sar         a5
    loopnez         a4, .Lswap_end
    ee.vld.128.ip   q0, a2, 0
    ee.vsr.32       q2, q0
    ee.andq         q2, q2, q1
    ee.andq         q3, q0, q1
    ee.vsl.32       q3, q3
    ee.orq          q2, q2, q3
    ee.vst.128.ip   q2, a2, 16
.Lswap_end:
    retw
    .size lvp_swap, .-lvp_swap
#endif
