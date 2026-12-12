# mu_render

ESP-IDF の RGB565 バッファに図形と TrueType 文字を描きます。描画先はアプリが用意します。液晶ドライバ、タッチ、画面ツリー、専用タスクの初期化は不要です。

## 使い方

ESP-IDF プロジェクトの `components/` に `mu_render` と隣の [mu_ttf](../mu_ttf) を置き、利用側の `idf_component_register` に `REQUIRES mu_render` を指定します。既存の [mu](../mu) を使う場合は 3 コンポーネントを置き、これまで通り `REQUIRES mu` と `#include "mu.h"` を使えます。

```c
#include "mu_render.h"

// 1 行 128 画素のうち左の 100 画素だけに描く。
void draw_hud(uint16_t *pixels, mu_font_t font, const char *text, size_t bytes)
{
    mu_area_t buffer = mu_rect(0, 0, 128, 32);
    mu_area_t visible = mu_rect(0, 0, 100, 32);
    mu_dc_t dc = {pixels, buffer, visible};
    mu_fill(&dc, &visible, MU_RGB(0x112244));
    size_t n = mu_text_fit(font, text, bytes, 96);
    mu_draw_text_n(&dc, 2, 0, font, MU_RGB(0xffffff), text, text + n);
}
```

- `buf` は `buf_area` 左上の画素を指します。行の間隔は `mu_w(&buf_area)` 画素です。矩形の右端と下端を含みます。`clip` は必ず `buf_area` の内側に置きます。
- 帯で描く場合は `buf_area` に帯の画面上の位置を指定します。グラデーションや角丸の元の矩形は帯ごとに変えず、クリップに任せます。
- `mu_font_add(ttf, size, px, &font)` で登録したフォントのデータは使用中も保持します。フォントと字形キャッシュは共有されるので、文字幅の計算も含め、呼び出し側で直列化します。
- `mu_text_fit` は幅に収まるバイト数を返します。禁則を考慮した行分割には `mu_text_line` を使います。P4 版の `mu_font_baseline` も使用できます。
- バッファを転送する時のバイト順の変換と DMA の完了待ちは表示側の責任です。S31 の描画単体版はコア 0 でも使えるように PIE を既定で無効にしています。mu のタスクをコア 1 に固定した場合は従来通り PIE を使います。

## 確認方法

[単体テスト](../../../test/mu_render/main/check.c) は液晶を使わず、全面、分割した帯、原点をずらしたタイルの画素と余白を検査します。ESP-IDF 6.2 の環境でリポジトリ直下から次のように実行します。

```powershell
Push-Location firmware/test/mu_render
$chip = "esp32s31"   # または esp32p4
idf.py --preview -B "build_$chip" -D IDF_TARGET=$chip -D SDKCONFIG="$PWD/build_$chip/sdkconfig" build
Push-Location "build_$chip"
python -m esptool --chip $chip merge-bin --pad-to-size 4MB -o merged.bin "@flash_args"
esp-emu --chip $chip --firmware merged.bin --exit-on MU_RENDER_OK
Pop-Location
Pop-Location
```

UI 全体の回帰テストは [mu_suite](../../../test/mu_suite/README.md) にあります。
