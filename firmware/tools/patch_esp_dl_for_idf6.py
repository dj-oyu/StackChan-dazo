#!/usr/bin/env python3
"""Re-apply the esp-dl 3.3.0 source fixes needed to build under ESP-IDF v6.0.

`managed_components/` is gitignored, so these patches are lost whenever the
component manager re-resolves dependencies (fresh clone, `idf.py fullclean`,
lockfile change). Run this script after dependency resolution and before
building, e.g.:

    python tools/patch_esp_dl_for_idf6.py

It is idempotent: already-patched files are detected and skipped. esp-dl 3.3.0
targets IDF <=5.5; IDF v6.0 (1) stopped transitively including <stdio.h>,
(2) shrank the ESP32-S3 ROM `struct autoload_config` from 8 fields to 4, and
(3) migrated mbedtls to tf-psa-crypto, moving <mbedtls/aes.h> to a private path.
All three only touch perf/encryption code paths that this firmware does not use
(unencrypted .espdl model, no DCache autoload tuning required).
"""
import sys
from pathlib import Path

ESP_DL = Path(__file__).resolve().parent.parent / "managed_components" / "espressif__esp-dl"

# Each entry: (relative path, marker that means "already patched", [(old, new), ...])
PATCHES = [
    (
        "dl/tool/src/dl_tool_cache.cpp",
        "ESP-IDF v6.0 compatibility (esp-dl 3.3.0)",
        [
            (
                '#include "dl_tool_cache.hpp"\n\nnamespace dl {',
                '#include "dl_tool_cache.hpp"\n\n'
                "// --- Local patch for ESP-IDF v6.0 compatibility (esp-dl 3.3.0) ---\n"
                "// IDF v6.0 no longer transitively includes <stdio.h> here, and it redefined the\n"
                "// ESP32-S3 ROM `struct autoload_config` from 8 fields to 4 ({ena,order,trigger,size}),\n"
                "// which breaks the 8-field initializers below. DCache autoload is a perf-only\n"
                "// optimization, so it is compiled out on IDF >= 6.0 (inference stays correct).\n"
                "#include <stdio.h>\n"
                '#include "esp_idf_version.h"\n\nnamespace dl {',
            ),
            (
                "    if (autoload_enable && (!preload_enable)) {\n"
                "        Cache_Disable_DCache_Autoload();\n"
                "        uint8_t input1_enable = (addr1 < SOC_EXTRAM_DATA_HIGH) ? 1 : 0;\n"
                "        uint8_t input2_enable = (addr2 < SOC_EXTRAM_DATA_HIGH) ? 1 : 0;\n"
                "        struct autoload_config config = {\n"
                "            CACHE_AUTOLOAD_POSITIVE,\n"
                "            autoload_trigger,\n"
                "            input1_enable,\n"
                "            input2_enable,\n"
                "            addr1,\n"
                "            size1, // autoload max size 0x03FFFFFF\n"
                "            addr2,\n"
                "            size2, // autoload max size 0x03FFFFFF\n"
                "        };\n"
                "        Cache_Config_DCache_Autoload(&config);\n"
                "        REG_SET_FIELD(EXTMEM_DCACHE_AUTOLOAD_CTRL_REG, EXTMEM_DCACHE_AUTOLOAD_SIZE, autoload_linesize); // default 0\n"
                "        Cache_Enable_DCache_Autoload();\n"
                "        // printf(\"autoload_start!\\n\");\n"
                "    }",
                "    if (autoload_enable && (!preload_enable)) {\n"
                "        Cache_Disable_DCache_Autoload();\n"
                "#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)\n"
                "        uint8_t input1_enable = (addr1 < SOC_EXTRAM_DATA_HIGH) ? 1 : 0;\n"
                "        uint8_t input2_enable = (addr2 < SOC_EXTRAM_DATA_HIGH) ? 1 : 0;\n"
                "        struct autoload_config config = {\n"
                "            CACHE_AUTOLOAD_POSITIVE,\n"
                "            autoload_trigger,\n"
                "            input1_enable,\n"
                "            input2_enable,\n"
                "            addr1,\n"
                "            size1, // autoload max size 0x03FFFFFF\n"
                "            addr2,\n"
                "            size2, // autoload max size 0x03FFFFFF\n"
                "        };\n"
                "        Cache_Config_DCache_Autoload(&config);\n"
                "        REG_SET_FIELD(EXTMEM_DCACHE_AUTOLOAD_CTRL_REG, EXTMEM_DCACHE_AUTOLOAD_SIZE, autoload_linesize); // default 0\n"
                "        Cache_Enable_DCache_Autoload();\n"
                "        // printf(\"autoload_start!\\n\");\n"
                "#else\n"
                "        // IDF v6.0: struct/ROM API changed; autoload left disabled (perf-only).\n"
                "        (void)addr1; (void)size1; (void)addr2; (void)size2;\n"
                "#endif\n"
                "    }",
            ),
            (
                "    if (autoload_enable && (!preload_enable)) {\n"
                "        Cache_Disable_DCache_Autoload();\n"
                "        uint8_t input1_enable = (addr1 < SOC_EXTRAM_DATA_HIGH) ? 1 : 0;\n"
                "        struct autoload_config config = {\n"
                "            CACHE_AUTOLOAD_POSITIVE,\n"
                "            autoload_trigger,\n"
                "            input1_enable,\n"
                "            0,\n"
                "            addr1,\n"
                "            size1, // autoload max size 0x03FFFFFF\n"
                "            addr1,\n"
                "            size1, // autoload max size 0x03FFFFFF\n"
                "        };\n"
                "        Cache_Config_DCache_Autoload(&config);\n"
                "        REG_SET_FIELD(EXTMEM_DCACHE_AUTOLOAD_CTRL_REG, EXTMEM_DCACHE_AUTOLOAD_SIZE, autoload_linesize); // default 0\n"
                "        Cache_Enable_DCache_Autoload();\n"
                "        // printf(\"autoload_start!\\n\");\n"
                "    }",
                "    if (autoload_enable && (!preload_enable)) {\n"
                "        Cache_Disable_DCache_Autoload();\n"
                "#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)\n"
                "        uint8_t input1_enable = (addr1 < SOC_EXTRAM_DATA_HIGH) ? 1 : 0;\n"
                "        struct autoload_config config = {\n"
                "            CACHE_AUTOLOAD_POSITIVE,\n"
                "            autoload_trigger,\n"
                "            input1_enable,\n"
                "            0,\n"
                "            addr1,\n"
                "            size1, // autoload max size 0x03FFFFFF\n"
                "            addr1,\n"
                "            size1, // autoload max size 0x03FFFFFF\n"
                "        };\n"
                "        Cache_Config_DCache_Autoload(&config);\n"
                "        REG_SET_FIELD(EXTMEM_DCACHE_AUTOLOAD_CTRL_REG, EXTMEM_DCACHE_AUTOLOAD_SIZE, autoload_linesize); // default 0\n"
                "        Cache_Enable_DCache_Autoload();\n"
                "        // printf(\"autoload_start!\\n\");\n"
                "#else\n"
                "        // IDF v6.0: struct/ROM API changed; autoload left disabled (perf-only).\n"
                "        (void)addr1; (void)size1;\n"
                "#endif\n"
                "    }",
            ),
        ],
    ),
    (
        "fbs_loader/src/fbs_loader.cpp",
        "ESP-IDF v6.0 migrated mbedtls to tf-psa-crypto",
        [
            (
                '#include "fbs_loader.hpp"\n#include "mbedtls/aes.h"\n',
                '#include "fbs_loader.hpp"\n'
                '#include "esp_idf_version.h"\n'
                "// ESP-IDF v6.0 migrated mbedtls to tf-psa-crypto and moved <mbedtls/aes.h> to a\n"
                "// private header, so esp-dl 3.3.0's AES include no longer resolves. Encrypted-model\n"
                "// loading is not used in this firmware (the UHD model is an unencrypted .espdl), so\n"
                "// on IDF >= 6.0 we drop the mbedtls dependency and stub the (unreachable) decryptor.\n"
                "#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)\n"
                '#include "mbedtls/aes.h"\n'
                "#else\n"
                "#include <cstdlib>\n"
                '#include "esp_log.h"\n'
                "#endif\n",
            ),
            (
                "void fbs_aes_crypt_ctr(const uint8_t *ciphertext, uint8_t *plaintext, size_t size, const uint8_t *key)\n"
                "{\n"
                "    mbedtls_aes_context aes_ctx;\n",
                "void fbs_aes_crypt_ctr(const uint8_t *ciphertext, uint8_t *plaintext, size_t size, const uint8_t *key)\n"
                "{\n"
                "#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)\n"
                "    mbedtls_aes_context aes_ctx;\n",
            ),
            (
                "    mbedtls_aes_crypt_ctr(&aes_ctx, size, &offset, nonce, stream_block, ciphertext, plaintext);\n"
                "    mbedtls_aes_free(&aes_ctx);\n"
                "}",
                "    mbedtls_aes_crypt_ctr(&aes_ctx, size, &offset, nonce, stream_block, ciphertext, plaintext);\n"
                "    mbedtls_aes_free(&aes_ctx);\n"
                "#else\n"
                "    // Unreachable: only encrypted models (header mode==1) hit this, and this build\n"
                "    // ships an unencrypted .espdl. Abort loudly rather than silently mis-decoding.\n"
                "    (void)ciphertext; (void)plaintext; (void)size; (void)key;\n"
                '    ESP_LOGE(TAG, "encrypted .espdl models are not supported on ESP-IDF >= 6.0");\n'
                "    abort();\n"
                "#endif\n"
                "}",
            ),
        ],
    ),
]


def main() -> int:
    if not ESP_DL.is_dir():
        print(f"[patch] esp-dl not found at {ESP_DL}\n"
              f"[patch] run `idf.py reconfigure` first to resolve dependencies.", file=sys.stderr)
        return 1

    failed = False
    for rel, marker, edits in PATCHES:
        path = ESP_DL / rel
        if not path.is_file():
            print(f"[patch] MISSING {rel} (esp-dl version changed?)", file=sys.stderr)
            failed = True
            continue
        text = path.read_text(encoding="utf-8")
        if marker in text:
            print(f"[patch] already patched: {rel}")
            continue
        new_text = text
        for old, new in edits:
            if old not in new_text:
                print(f"[patch] PATTERN NOT FOUND in {rel} (esp-dl version changed?)", file=sys.stderr)
                failed = True
                break
            new_text = new_text.replace(old, new, 1)
        else:
            path.write_text(new_text, encoding="utf-8")
            print(f"[patch] patched: {rel}")
    if failed:
        print("[patch] one or more patches failed; build may not succeed under IDF v6.0.", file=sys.stderr)
        return 1
    print("[patch] done.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
