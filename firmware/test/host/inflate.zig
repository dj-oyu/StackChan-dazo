// PC のテスト用の jdict_inflate（raw deflate を展開する）。本体では ROM の tinfl を使う（agent/components/tts_dict）。
// 展開したバイト数を返す。壊れている・dst に入りきらないときは -1
const std = @import("std");

export fn jdict_inflate(dst: [*]u8, dst_n: usize, src: [*]const u8, src_n: usize) c_int {
    var in: std.Io.Reader = .fixed(src[0..src_n]);
    var out: std.Io.Writer = .fixed(dst[0..dst_n]);
    var d: std.compress.flate.Decompress = .init(&in, .raw, &.{});
    const n = d.reader.streamRemaining(&out) catch return -1;
    return @intCast(n);
}
