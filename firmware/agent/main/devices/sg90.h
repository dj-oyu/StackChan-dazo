// raw は 1 度あたり 3.2。正面の pitch 14 度は 620 + round(14 * 3.2)。
#pragma once
// 最後に出した値との差で判定。小さい変化も積算し、正面だけは正確に戻す。
constexpr bool sg90_change(int last, int us) {
    return us != last && (us == 1500 || us - last >= 7 || last - us >= 7);
}
constexpr int sg90_us(int id, int raw) {
    const int delta = (id == 1 ? 460 : 665) - raw;
    const int us = 1500 + (delta * 125 + (delta < 0 ? -36 : 36)) / 72;
    const int lo = id == 1 ? 1361 : 1278, hi = id == 1 ? 1639 : 1550;
    return us < lo ? lo : us > hi ? hi : us;
}
