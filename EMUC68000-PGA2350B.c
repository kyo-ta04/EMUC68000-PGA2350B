// EMUC68000-PGA2350B
// MicroPython EMUC68000-PGA2350B.py の C SDK 移植。
// PGA2350 (RP2350B) が MC68000 の非同期バスを GPIO で受ける。
//
//   GPIO 0-15   D0-D15   in/out (pull-up, アイドル時は Hi-Z)
//   GPIO 16-38  A1-A23   in (pull-up)
//   GPIO 40     LDS#     in (pull-up)
//   GPIO 41     UDS#     in (pull-up)
//   GPIO 42     R/W#     in (pull-up)  H=Read L=Write
//   GPIO 43     AS#      in (pull-up)
//   GPIO 44     DTACK#   out, 常時 L (アサート)
//   GPIO 45     RESET#   out, 起動時 L
//   GPIO 46     CLK      PWM, 50%

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/pwm.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/qmi.h"  // QMI 300 MHz trial: M1_TIMING rescale
#include "hardware/vreg.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "tusb.h" // TinyUSB
#include "flash_catalog.h"  // FLASH catalog (B: drive, generated): COM images + stocked files


#define PIN_LDS   40u
#define PIN_UDS   41u
#define PIN_RW    42u
#define PIN_AS    43u
#define PIN_DTACK 44u
#define PIN_RESET 45u
#define PIN_CLK   46u

#define LDS_MASK (1u << (PIN_LDS - 32u))
#define UDS_MASK (1u << (PIN_UDS - 32u))
#define RW_MASK  (1u << (PIN_RW - 32u))
#define AS_MASK  (1u << (PIN_AS - 32u))
#define DTACK_MASK (1u << (PIN_DTACK - 32u))
#define CTRL_MASK (LDS_MASK | UDS_MASK | RW_MASK | AS_MASK)
#define DS_MASK  (LDS_MASK | UDS_MASK)

#define DATA_MASK 0xFFFFu

// #define ACIA_BASE 0x00E000u
#define ACIA_BASE 0x80E000u
#define ACIAD     ACIA_BASE
#define ACIAC     (ACIA_BASE + 1u)

// #define MEMORY_SIZE 65536u
// #define MEMADRS_MASK 0xFFFFu

// #define MEMORY_SIZE 131072u 262,144
// #define MEMADRS_MASK 0x1FFFFu

#define MEMORY_SIZE 262144u     // 256KByte
#define MEMADRS_MASK 0x3FFFFu

#define DUMP_MAX    500
// #define MC68K_CLK   1000000u  // Kyo bench setting: 1 MHz (Rev1.1 tree matches)
// #define MC68K_CLK   5000000u  // 5 MHz: tape DATA reads miss on shell firmware
#define MC68K_CLK   4000000u  // operating clock 4 MHz (Kyo decision 2026-12-05)
#define CLK_BOOT_HZ 100000u

// イメージ選択はシェルの E/M/R/V コマンド (R2.6b、純プロンプト制)。
// MS-BASIC 68K のイメージはいずれも自前のリセットベクタを持つ $0 配置
// なので、選択時は 0 番地へ置くだけでよい。

// 0 番地に載せるイメージ。1=test1, 2=test2, 3=test3, 4=test4
#ifndef TEST_SELECT
#define TEST_SELECT 5
#endif



// 68000 memory emulation area (64KB) aligned to 64KB boundary for performance
static uint8_t __attribute__((aligned(65536))) __not_in_flash("bus_memory")  memory[MEMORY_SIZE];

static uint32_t dump_high[DUMP_MAX];
static uint32_t dump_low[DUMP_MAX];
static int di;

// SSP=0, PC=0。0x0008 で JMP $0008 を繰り返す
static const uint8_t test1[] = {
    0x00, 0x00, 0x00, 0x00,  // SP 0x0000
    0x00, 0x00, 0x00, 0x00,  // PC 0x0000
    0x4E, 0xF8, 0x00, 0x08   // 0008: JMP ($0008).W
};

// $4000 のバイトをインクリメントして 0x0008 に戻る
static const uint8_t test2[] = {
    // リセットベクトル (0x0000-0x0007)
    0x00, 0x00, 0x10, 0x00,  // 0x0000: 初期SSP 0x00001000
    0x00, 0x00, 0x00, 0x08,  // 0x0004: 初期PC  0x00000008
    // プログラム (0x0008-0x0015)
    0x41, 0xF8, 0x40, 0x00,  // 0x0008: LEA    $4000, A0
    0x10, 0x10,              // 0x000C: MOVE.B (A0), D0
    0x52, 0x00,              // 0x000E: ADDQ.B #1, D0
    0x10, 0x80,              // 0x0010: MOVE.B D0, (A0)
    0x4E, 0xF8, 0x00, 0x08   // 0x0012: JMP    $0008
};

// Hello MC68008 World (リセットベクタ + putc/puts)
static const uint8_t test3[] = {
    // 0x0000: リセットベクトル領域
    0x00, 0x00, 0xA0, 0x00,                         // 0x0000: 初期SSP ($0000A000)
    0x00, 0x00, 0x00, 0x08,                         // 0x0004: 初期PC ($00000008)
    
    // 0x0008: メインプログラム領域
    0x41, 0xFA, 0x00, 0x2C,                         // 0x0008: LEA MSG(PC), A0  (PC+$002C = 0x0036)
    0x61, 0x00, 0x00, 0x1C,                         // 0x000C: BSR.W PUTS       (PC+$001C = 0x002A)
    0x60, 0xFE,                                     // 0x0010: BRA.S *          (無限ループ)
    
    // 0x0012: 1文字出力サブルーチン (PUTCHAR)
    0x48, 0x40,                                     // 0x0012: SWAP D0          (送信文字を上位ワードへ退避)
    0x10, 0x39, 0x00, 0x80, 0xE0, 0x01,             // 0x0014: MOVE.B $80E001, D0 (ステータスレジスタ)
    0xC0, 0x3C, 0x00, 0x02,                         // 0x001A: AND.B #$02, D0   (TDREチェック)
    0x67, 0xF4,                                     // 0x001E: BEQ.S WAIT_TX    (-12バイト = 0x0014)
    0x48, 0x40,                                     // 0x0020: SWAP D0          (送信文字を下位バイトへ復帰)
    0x13, 0xC0, 0x00, 0x80, 0xE0, 0x00,             // 0x0022: MOVE.B D0, $80E000 (データ送信)
    0x4E, 0x75,                                     // 0x0028: RTS
    
    // 0x002A: 文字列出力サブルーチン (PUTS)
    0x10, 0x18,                                     // 0x002A: MOVE.B (A0)+, D0
    0x67, 0x00, 0x00, 0x06,                         // 0x002C: BEQ.W PUTS_END   (PC+$0006 = 0x0034)
    0x61, 0xE0,                                     // 0x0030: BSR.S PUTCHAR    (-32バイト = 0x0012)
    0x60, 0xF6,                                     // 0x0032: BRA.S PUTS       (-10バイト = 0x002A)
    0x4E, 0x75,                                     // 0x0034: RTS
    
    // 0x0036: 文字列データ領域 (MSG)
    0x0D, 0x0A,                                     // 0x0036: CR, LF
    0x48, 0x65, 0x6C, 0x6C, 0x6F, 0x20, 0x4D, 0x43, // 0x0038: "Hello MC"
    0x36, 0x38, 0x30, 0x30, 0x38, 0x20, 0x57, 0x6F, // 0x0040: "68008 Wo"
    0x72, 0x6C, 0x64, 0x21,                         // 0x0048: "rld!"
    0x0D, 0x0A, 0x0D, 0x0A,                         // 0x004C: CR, LF, CR, LF
    0x00                                            // 0x0050: ヌル終端文字
};

// ACIA ループバック。$80E001 bit0(RDRF) を待って $80E000 を読み、
// bit1(TDRE) を待って同じバイトを $80E000 へ書く。
static const uint8_t test4[] = {
    0x00, 0x00, 0xA0, 0x00,              // 0x0000: 初期SSP 0x0000A000
    0x00, 0x00, 0x00, 0x08,              // 0x0004: 初期PC  0x00000008
    0x10, 0x39, 0x00, 0x80, 0xE0, 0x01,  // 0x0008: MOVE.B $80E001, D0
    0x02, 0x00, 0x00, 0x01,              // 0x000E: ANDI.B #1, D0
    0x67, 0xF4,                          // 0x0012: BEQ.S  $000008
    0x10, 0x39, 0x00, 0x80, 0xE0, 0x00,  // 0x0014: MOVE.B $80E000, D0
    0x12, 0x39, 0x00, 0x80, 0xE0, 0x01,  // 0x001A: MOVE.B $80E001, D1
    0x02, 0x01, 0x00, 0x02,              // 0x0020: ANDI.B #2, D1
    0x67, 0xF4,                          // 0x0024: BEQ.S  $001A
    0x13, 0xC0, 0x00, 0x80, 0xE0, 0x00,  // 0x0026: MOVE.B D0, $80E000
    0x60, 0xDA                           // 0x002C: BRA.S  $0008
};

static void load_to_memory(const uint8_t *data, size_t len, uint32_t offset) {
    if (offset >= MEMORY_SIZE) {
        return;
    }
    if (offset + len > MEMORY_SIZE) {
        len = MEMORY_SIZE - offset;
    }
    memcpy(memory + offset, data, len);
}

// FLASH 目録を名前で引く (収録順に依存しない)。Core0 専用
// (images_init / 表示 / 'V' の仕込み)。バス周期内では使わない。
static const flash_cat_entry_t *cat_find(const char *name) {
    for (uint32_t i = 0; i < FLASH_CATALOG_COUNT; i++) {
        if (flash_catalog[i].name && strcmp(flash_catalog[i].name, name) == 0) {
            return &flash_catalog[i];
        }
    }
    return NULL;
}

static const uint8_t *selected_test(size_t *len, const char **name) {
    switch (TEST_SELECT) {
    case 1:
        *len = sizeof test1;
        *name = "test1";
        return test1;
    case 2:
        *len = sizeof test2;
        *name = "test2";
        return test2;
    case 3:
        *len = sizeof test3;
        *name = "test3";
        return test3;
    case 4:
        *len = sizeof test4;
        *name = "test4";
        return test4;
    case 5: {
        // E イメージは目録 EHBASIC.COM 行のペイロード (COM ヘッダ16B の後)。
        const flash_cat_entry_t *e = cat_find("EHBASIC.COM");
        if (e && e->type == FC_TYPE_COM && e->data && e->len >= 16u) {
            uint32_t plen = e->payload_len;
            if (plen > e->len - 16u) {
                plen = e->len - 16u;
            }
            *len = plen;
            *name = e->name;
            return e->data + 16;
        }
        *len = 0;
        *name = "EHBASIC.COM";
        return NULL;
    }
    default:
        *len = sizeof test3;
        *name = "test3";
        return test3;
    }
}

static void pin_input(uint pin) {
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_IN);
}


static void pin_input_pullup(uint pin) {
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_IN);
    gpio_pull_up(pin);
}

static void pin_output_low(uint pin) {
    gpio_init(pin);
    gpio_put(pin, 0);
    gpio_set_dir(pin, GPIO_OUT);
}

static void pin_output_high(uint pin) {
    gpio_init(pin);
    gpio_put(pin, 1);
    gpio_set_dir(pin, GPIO_OUT);
}

// 50% PWM。GPIO46 は RP2350B の PWM slice 11 ch A。
static void clk_set_hz(uint32_t freq_hz) {
    uint slice = pwm_gpio_to_slice_num(PIN_CLK);
    uint chan = pwm_gpio_to_channel(PIN_CLK);
    uint32_t sys = clock_get_hz(clk_sys);
    uint32_t div = 1;
    uint32_t top = sys / freq_hz;

    while (top > 65536u && div < 255u) {
        div++;
        top = sys / (freq_hz * div);
    }
    if (top < 2u) {
        top = 2u;
    }

    pwm_set_clkdiv_int_frac(slice, (uint8_t)div, 0);
    pwm_set_wrap(slice, (uint16_t)(top - 1u));
    pwm_set_chan_level(slice, chan, (uint16_t)(top / 2u));
    pwm_set_enabled(slice, true);
}

static void clk_start(void) {
    gpio_set_function(PIN_CLK, GPIO_FUNC_PWM);
    clk_set_hz(CLK_BOOT_HZ);
}

static void clk_stop(void) {
    uint slice = pwm_gpio_to_slice_num(PIN_CLK);
    pwm_set_enabled(slice, false);
    gpio_set_function(PIN_CLK, GPIO_FUNC_SIO);
    gpio_set_dir(PIN_CLK, GPIO_IN);
}

// Python の data_bus_set_output と同じ順序。
// uds/lds はマスク値そのもの (0 ならそのレーンがアサート)。
static inline void data_bus_set_output(uint32_t uds, uint32_t lds, uint32_t data) {
    uint32_t dm = 0;
    if (uds == 0) {
        dm = 0xFF00u;
    }
    if (lds == 0) {
        dm |= 0x00FFu;
    }
    sio_hw->gpio_clr = dm;
    sio_hw->gpio_set = dm & data;
    sio_hw->gpio_oe_set = dm;
    sio_hw->gpio_oe_clr = DATA_MASK & ~dm;
}

static inline void data_bus_set_input(void) {
    sio_hw->gpio_oe_clr = DATA_MASK;
}

//  USB CDC へ出す。
static void acia_output_usb(uint8_t ch) {
    if (!stdio_usb_connected()) {
        return;
    }
    putchar_raw((int)ch);
    stdio_flush();
}

// GPIO16-31 が A1-A16、GPIO32-38 が A17-A23。
static inline uint32_t bus_address(uint32_t high, uint32_t low) {
    return (((high & 0x7Fu) << 17) | (low >> 15)) & 0x00FFFFFEu;
}

// GPIO0-31 と GPIO32-47 を読む。__force_inline なので呼び出しには残らず、
// その場の2本のロードになる。
__force_inline static void read_all_gpio(uint32_t *low, uint32_t *high) {
    *low = sio_hw->gpio_in;
    *high = sio_hw->gpio_hi_in;
}

// DTACK direct SIO control (for speed in busemu)
static inline void dtack_low(void)  { sio_hw->gpio_out = sio_hw->gpio_out & ~DTACK_MASK; }  // assert (active low)
static inline void dtack_high(void) { sio_hw->gpio_out = sio_hw->gpio_out |  DTACK_MASK; }  // deassert (high)


// 通信専用のコア0,1で共有するUART通信のためのグローバル変数
static volatile uint8_t __attribute__((section(".scratch_x"))) uart_tx_data; // 送信データバッファ(Z80からPicoへ: 1バイト)
static volatile uint8_t __attribute__((section(".scratch_x"))) uart_rx_data; // 受信データバッファ(PicoからZ80へ: 1バイト)
static volatile bool __attribute__((section(".scratch_x"))) uart_tx_ready; // 送信可フラグ (true=Ready, false=Busy)
static volatile bool __attribute__((section(".scratch_x"))) uart_rx_ready; // 受信完了フラグ (true=Ready, false=Empty)
static volatile bool __attribute__((section(".scratch_x"))) exit_flag = false;
static volatile bool reset_off_requested = false;
static alarm_id_t reset_alarm_id = -1;  // shell: 再走時のキャンセル用

// --- 仮想紙テープ装置 (PSRAM 0-7 + FLASH 目録 8 以降、R2.6b で均一化) ---
// レジスタ仕様と D1-D6 の決定は tape-step1-memo-2026-11-05.md が正本。
// ACIA と同じくワードアドレス単位で見える:
//   $80E100 DATA(R/W,UDS) / STATUS(R,LDS)
//   $80E102 SLOT(W,UDS)   / CMD(W,LDS)
//   $80E104 LEN0(R,UDS)   / LEN1(R,LDS)
//   $80E106 LEN2(R,UDS)   / NAMEDAT(R/W,LDS)
//   $80E108 NAMECMD(W,UDS)/ NAMESTAT(R,UDS) / SUMLO(R,LDS)
//   $80E10A SUMHI(R,UDS)  / SYSCTL(W,LDS)
// スロット 8 以降は FLASH 目録 (B: ドライブ、flash_catalog.h 生成物)
// への写像でリードオンリー。SLOT 値 8+i が目録 i 番目を指し、DATA 読み
// は目録ポインタの表引き1回で O(1) を保つ (バス周期内で sum 計算や
// 走査はしない)。長さ・sum・名前は images_init が目録から SRAM 側へ
// 写す。名前表はファーム所有 (シェルと名前チャンネルの両方が触るが、
// シェル動作中は 68K 停止、68K 実行中はシェル不在で競合しない)。
// 状態は静的変数のゼロ初期化がそのまま電源投入時の仕様
// (選択スロット=0、全スロット RP=WP=0、エラー=0、名前なし)。
#define TAPE_BASE   0x80E100u
#define TAPE_PSRAM_SLOTS 8u
#define TAPE_SLOTS  (TAPE_PSRAM_SLOTS + FLASH_CATALOG_MAX)  // 配列容量 (8+32=40)
// 選択可能なスロット数: PSRAM 0-7 と目録 8..8+FLASH_CATALOG_COUNT-1。
#define TAPE_VALID_SLOTS (TAPE_PSRAM_SLOTS + FLASH_CATALOG_COUNT)

// Firmware revision tag. Bump on every firmware change; printed at
// boot so a screenshot identifies the exact firmware build.
#define FW_REV "r28-2026-12-08a"
#define TAPE_SIZE   0x100000u   // PSRAM 1 スロット = 1MB
#define TAPE_PSRAM  ((volatile uint8_t *)0x15000000u)  // QMI CS1 キャッシュなしウィンドウ

static uint32_t tape_rp[TAPE_SLOTS];
static uint32_t tape_wp[TAPE_SLOTS];  // 目録帯では目録 len を保持 (images_init)
static uint32_t tape_slot;
static bool     tape_error;

// 名前表と名前チャンネル (R2.6b)。名前は ASCII 最大16字、
// 登録/照会時に大文字化する (正規化はファームの仕事)。
#define NAME_MAX 16u
static char tape_name[TAPE_SLOTS][NAME_MAX + 1];
static uint32_t tape_name_len[TAPE_SLOTS];
static uint16_t slot_sum[TAPE_SLOTS];  // 増分維持の BSD sum
static char name_buf[NAME_MAX + 1];
static uint32_t name_len;       // name_buf のバイト数
static uint32_t name_rp;        // NAMEDAT 読みカーソル
static uint8_t name_stat;       // 直前コマンドの結果
static uint16_t name_sum;       // CMD 5 の BSD sum
static bool name_direct;        // NAMEDAT 書き込み先が選択スロットの名前
static bool name_from_slot;     // NAMEDAT 読み出し元が選択スロットの名前

static inline bool tape_is_flash(void) {
    return tape_slot >= TAPE_PSRAM_SLOTS;
}

static inline uint32_t tape_length(void) {
    // 目録帯も tape_wp に目録 len を入れてある (images_init)。
    // バス周期内で目録表を引かないため。
    return tape_wp[tape_slot];
}

// スロット内容へのポインタ (PSRAM は書き込み可、目録帯は目録ポインタ)。
// 目録範囲外は長さ0なので読まれないが、NULL を返さない。
static inline const volatile uint8_t *tape_data_ptr(uint32_t slot) {
    if (slot >= TAPE_PSRAM_SLOTS) {
        uint32_t idx = slot - TAPE_PSRAM_SLOTS;
        if (idx < FLASH_CATALOG_COUNT) {
            return flash_catalog[idx].data;
        }
        static const uint8_t zero_byte = 0;
        return &zero_byte;
    }
    return TAPE_PSRAM + slot * TAPE_SIZE;
}

static inline uint32_t slot_length(uint32_t slot) {
    return tape_wp[slot];
}

// BSD sum: 16 ビットを右へ 1 回転してバイトを加える (家の規律)。
static inline uint16_t bsd_sum_update(uint16_t s, uint8_t b) {
    return (uint16_t)((s >> 1) + ((s & 1u) << 15) + b);
}

static uint16_t slot_bsd_sum(uint32_t slot) {
    const volatile uint8_t *p = tape_data_ptr(slot);
    uint32_t n = slot_length(slot);
    uint16_t s = 0;
    for (uint32_t i = 0; i < n; i++) {
        s = bsd_sum_update(s, p[i]);
    }
    return s;
}

// 名前チャンネルのコマンド (NAMECMD 書き込み)。全コマンド
// O(1) でバス周期内に収めること (重い処理は BASIC 側で回す)。
// 0 バッファ消去 / 1 登録終了 / 3 選択スロットの名前消去 /
// 4 選択スロットの名前読み出し開始 (NAMESTAT = 名前長) /
// 5 選択スロットの BSD sum を SUMLO/SUMHI へ /
// 6 登録開始 (以降の NAMEDAT 書き込みが選択スロットの名前へ
//    直接入り、大文字化もその場でやる)。
// 照会 (名前 -> スロット) は BASIC 側が CMD 4 で全スロットを
// 走査して行う。CMD 4 は目録帯でも目録名を返す (tape_name に
// images_init が写してある)。CMD 3 (名前消去) と CMD 6 (登録開始)
// は FLASH 目録帯ではガードし、NAMESTAT=$FF で何も変えない
// (目録名は焼き込みで、SRAM 写しも書き換えさせない)。
static void __time_critical_func(tape_name_command(uint8_t v)) {
    switch (v) {
    case 0:
        name_len = 0;
        name_rp = 0;
        name_buf[0] = '\0';
        name_direct = false;
        name_from_slot = false;
        name_stat = 0;
        break;
    case 1:
        name_direct = false;
        name_stat = 0;
        break;
    case 3:
        if (tape_is_flash()) {
            name_stat = 0xFF;
            break;
        }
        tape_name[tape_slot][0] = '\0';
        tape_name_len[tape_slot] = 0;
        name_stat = 0;
        break;
    case 4:
        name_rp = 0;
        name_from_slot = true;
        name_stat = (uint8_t)tape_name_len[tape_slot];
        break;
    case 5:
        name_sum = slot_sum[tape_slot];
        name_stat = 0;
        break;
    case 6:
        if (tape_is_flash()) {
            name_stat = 0xFF;
            break;
        }
        tape_name[tape_slot][0] = '\0';
        tape_name_len[tape_slot] = 0;
        name_direct = true;
        name_stat = 0;
        break;
    default:
        name_stat = 0xFF;
        break;
    }
}

static inline uint8_t tape_status(void) {
    uint8_t r = 0;
    if (tape_rp[tape_slot] < tape_wp[tape_slot]) {
        r |= 0x01u;  // bit0: データあり
    }
    if (tape_slot < TAPE_PSRAM_SLOTS) {
        if (tape_wp[tape_slot] < TAPE_SIZE) {
            r |= 0x02u;  // bit1: 書き込み可
        }
    } else {
        r |= 0x04u;  // bit2: FLASH スロット
    }
    if (tape_error) {
        r |= 0x08u;  // bit3: エラー
    }
    return r;
}

static inline uint8_t tape_read_data(void) {
    if (tape_rp[tape_slot] >= tape_wp[tape_slot]) {
        return 0;  // D1: EOF は $00 を返し、RP は進めない
    }
    // 目録帯は表引き1回でデータポインタを得る。tape_slot は
    // tape_select で目録範囲内に限られ、範囲外スロットは
    // tape_wp=0 で上の EOF 判定に落ちる。
    uint8_t r = tape_slot < TAPE_PSRAM_SLOTS
        ? TAPE_PSRAM[tape_slot * TAPE_SIZE + tape_rp[tape_slot]]
        : flash_catalog[tape_slot - TAPE_PSRAM_SLOTS].data[tape_rp[tape_slot]];
    tape_rp[tape_slot]++;
    return r;
}

static inline void tape_write_data(uint8_t v) {
    if (tape_is_flash() || tape_wp[tape_slot] >= TAPE_SIZE) {
        tape_error = true;  // D2: 満杯/FLASH への書き込みは無視してエラー
        return;
    }
    TAPE_PSRAM[tape_slot * TAPE_SIZE + tape_wp[tape_slot]] = v;
    tape_wp[tape_slot]++;
    slot_sum[tape_slot] = bsd_sum_update(slot_sum[tape_slot], v);
}

static inline void tape_select(uint8_t v) {
    tape_error = false;  // D4: まずクリア
    // 有効範囲は PSRAM 0-7 と目録 8..8+FLASH_CATALOG_COUNT-1。
    if (v < TAPE_VALID_SLOTS) {
        tape_slot = v;   // D6: 選択では巻き戻さない (RP/WP はスロットごとに保持)
    } else {
        tape_error = true;  // D3: 範囲外はエラーを立て、選択は変えない
    }
}

static inline void tape_command(uint8_t v) {
    tape_error = false;  // D4: まずクリア
    if (v == 1u) {
        tape_rp[tape_slot] = 0;  // 巻き戻し
    } else if (v == 2u) {
        if (tape_is_flash()) {
            tape_error = true;  // FLASH は消せない
        } else {
            tape_wp[tape_slot] = 0;  // 新規テープ
            tape_rp[tape_slot] = 0;
            slot_sum[tape_slot] = 0;
        }
    }
    // D5: 未定義 CMD は無視
}

static inline uint8_t tape_len_byte(uint32_t part) {  // part = 0,1,2
    return (uint8_t)(tape_length() >> (8u * part));
}



void __time_critical_func(bus_emu(void)) {
    uart_tx_data = 0;      // 送信データ初期化
    uart_rx_data = 0;      // 受信データ初期化
    uart_tx_ready = true;  // 送信準備完了
    uart_rx_ready = false; // 受信バッファは空
    exit_flag = false;     // 終了フラグ初期化

    absolute_time_t start = get_absolute_time();
    uint32_t prev = 0;

    while (true) {
        uint32_t low;
        uint32_t high;
        read_all_gpio(&low, &high);
        uint32_t s = high & CTRL_MASK;

        if (s != prev) {
            uint32_t rw = high & RW_MASK;
            uint32_t uds = high & UDS_MASK;
            uint32_t lds = high & LDS_MASK;
            if ((uds == 0) || (lds == 0)) {
                uint32_t adrs = bus_address(high, low);
                // uint16_t ad = (uint16_t)adrs; // 64KBメモリー領域は下位16bitでミラー
                uint32_t ad = (adrs & MEMADRS_MASK); // 256KBメモリー領域は下位18bitでミラー
                uint32_t data = low & DATA_MASK;
                // 高速経路: bit23=0 はメモリー (I/O は $80E000 と
                // $80E100 のみ)。通常アクセスの判定を 1 回に減らす
                // (5 MHz 余裕確保の試行、2026-12-05)。
                if ((adrs & 0x800000u) == 0u) {
                    goto bus_memory;
                } else if (adrs >= TAPE_BASE && adrs <= TAPE_BASE + 10u) {  // TAPE アクセス
                    uint32_t reg = adrs - TAPE_BASE;  // 0,2,4,6,8,10 (ワード単位)
                    if (rw) {           //  READ TAPE
                        if (uds == 0) {
                            uint8_t r = 0;  // SLOT/CMD は書き込み専用、読みは 0
                            if (reg == 0u) {
                                r = tape_read_data();
                            } else if (reg == 4u) {
                                r = tape_len_byte(0);
                            } else if (reg == 6u) {
                                r = tape_len_byte(2);
                            } else if (reg == 8u) {
                                r = name_stat;  // NAMESTAT
                            } else if (reg == 10u) {
                                r = (uint8_t)(name_sum >> 8);  // SUMHI
                            }
                            data = (data & 0x00FFu) | ((uint32_t)r << 8);
                        }
                        if (lds == 0) {
                            uint8_t r = 0;
                            if (reg == 0u) {
                                r = tape_status();
                            } else if (reg == 4u) {
                                r = tape_len_byte(1);
                            } else if (reg == 6u) {
                                // NAMEDAT: 名前の次バイト
                                if (name_from_slot) {
                                    r = name_rp < tape_name_len[tape_slot]
                                        ? (uint8_t)tape_name[tape_slot][name_rp++]
                                        : 0;
                                } else {
                                    r = name_rp < name_len
                                        ? (uint8_t)name_buf[name_rp++] : 0;
                                }
                            } else if (reg == 8u) {
                                r = (uint8_t)(name_sum & 0xFFu);  // SUMLO
                            }
                            data = (data & 0xFF00u) | r;
                        }
                        data_bus_set_output(uds, lds, data);
                        low = (low & ~DATA_MASK) | data;
                    } else {            //  WRITE TAPE
                        if (uds == 0) {
                            uint8_t v = (uint8_t)(data >> 8);
                            if (reg == 0u) {
                                tape_write_data(v);
                            } else if (reg == 2u) {
                                tape_select(v);
                            } else if (reg == 8u) {
                                tape_name_command(v);  // NAMECMD
                            }
                            // STATUS/LEN は読み取り専用。書き込みは無視
                        }
                        if (lds == 0) {
                            uint8_t v = (uint8_t)(data & 0xFFu);
                            if (reg == 2u) {
                                tape_command(v);
                            } else if (reg == 6u) {
                                // NAMEDAT: 名前へ追加 (大文字化込み)。
                                // 目録帯では直接登録を塞ぐ (CMD6 ガードの
                                // 迂回防止: PSRAM で開始した登録がスロット
                                // 切替で目録名へ漏れない)。
                                if (v >= 'a' && v <= 'z') {
                                    v = (uint8_t)(v - 'a' + 'A');
                                }
                                if (name_direct && !tape_is_flash()) {
                                    uint32_t n = tape_name_len[tape_slot];
                                    if (n < NAME_MAX) {
                                        tape_name[tape_slot][n] = (char)v;
                                        tape_name[tape_slot][n + 1] = '\0';
                                        tape_name_len[tape_slot] = n + 1;
                                    }
                                } else if (name_len < NAME_MAX) {
                                    name_buf[name_len++] = (char)v;
                                    name_buf[name_len] = '\0';
                                }
                            } else if (reg == 10u) {
                                // SYSCTL: $01 = シェルへ退出 (SYSTEM)
                                if (v == 1u) {
                                    exit_flag = true;
                                }
                            }
                        }
                    }
                } else if (adrs != ACIA_BASE) {  // I/O は全アドレスで判定
                bus_memory:
                    if (rw) {           //  READ メモリー
                        if (uds == 0) {
                            data = (data & 0x00FFu) | ((uint32_t)memory[ad] << 8);
                        }
                        if (lds == 0) {
                            data = (data & 0xFF00u) | memory[ad + 1u];
                        }
                        data_bus_set_output(uds, lds, data);
                        low = (low & ~DATA_MASK) | data;
                    } else {            //  WRITE メモリー
                        if (uds == 0) {
                            memory[ad] = (uint8_t)(data >> 8);
                        }
                        if (lds == 0) {
                            memory[ad + 1u] = (uint8_t)(data & 0xFFu);
                        }
                    }
                } else {    // I/O アクセス
                    if (rw) { // READ ACIA
                        // LDS: ACIAC ($E001) status TDRE RDRF. UDS: ACIAD ($E000)
                        if (lds == 0) { // ACIC $E001
                            uint8_t r = uart_rx_ready ? 0x01 : 0x00;  // RDRF
                            r |= uart_tx_ready ? 0x02 : 0x00;         // TDRE
                            data = (data & 0xFF00u) | r;
                        }
                        if (uds == 0) { // UDS: ACIAD ($E000) RX data
                            uint32_t r = uart_rx_ready ? ((uint32_t)uart_rx_data << 8) : 0;
                            uart_rx_ready = false;  // consume the char
                            data = (data & 0x00FFu) | r;
                        }
                        data_bus_set_output(uds, lds, data);
                        low = (low & ~DATA_MASK) | data;
                    } else { // WRITE ACIA
                        if (uds == 0) {
                        // acia_output_usb(data);
                            if (uart_tx_ready) {       // 送信可能な場合のみ送信データを格納
                                uart_tx_data = (data >> 8);
                                uart_tx_ready = false; // mark as busy
                            }
                        }
                    }
                }
                if (false) {
                    if (di < DUMP_MAX) {
                        dump_high[di] = high;
                        dump_low[di] = low;
                        di++;
                    }
                }
            } else {
                data_bus_set_input();
            }
            prev = s;
        }
        if (exit_flag) {
            break;  // exit on Ctrl-\ from UART
        }
        if (false) {
            if (absolute_time_diff_us(start, get_absolute_time()) > 5000 * 1000) {
                gpio_put(PIN_RESET, 0);
                break;
            }
        }
/*
        if (!uart_tx_ready) {
            acia_output_usb(uart_tx_data);
            uart_tx_ready = true; // 送信完了（readyに戻す）
        }
        if (!uart_rx_ready) {
            int ch = getchar_timeout_us(0);
            if (ch >= 0) {
                if (ch == 0x1C) { // Ctrl-\で終了
                    break;
                }
                uart_rx_data = (uint8_t)ch;
                uart_rx_ready = true;
            }
        }
*/
        tight_loop_contents();
    }
}


static void reset_off(void);


//
// --- UART Task (Core 0) ---
//
void uart_task(void) {
    printf("task UART start - Core0\n\n");
    while (true) {
        if (exit_flag) {
            break;  // SYSTEM 命令 (SYSCTL) による退出
        }
        if (reset_off_requested) {
            reset_off_requested = false;
            reset_off();
        }
        if (!uart_tx_ready) {
            acia_output_usb(uart_tx_data);
            uart_tx_ready = true; // 送信完了（readyに戻す）
        }
        // 受信は 1 バイトゲート式: 68K が RX を消費した
        // ときだけ USB から次を取り込む (バッファリングは
        // 取りこぼしの原因になるため入れない。68K が
        // 消費しない状態では Ctrl-\ が効かないことが
        // あるが、それは承知の上 -- Kyo 2026-12-07)。
        if (!uart_rx_ready) {
            int ch = getchar_timeout_us(0);
            if (ch >= 0) {
                if (ch == 0x1C) { // Ctrl-\で終了
                    break;
                }
                uart_rx_data = (uint8_t)ch;
                uart_rx_ready = true;
            }
        }
        sleep_us(500); // 500us待機（CPU負荷を下げるため）
    }
    exit_flag = true;
}


static void reset_off(void) {
    printf("RESET-OFF\n");
    printf("MC68K_CLK = %.3fkHz..\n", MC68K_CLK / 1000.0);
    clk_set_hz(MC68K_CLK);
    sleep_ms(1);
    gpio_put(PIN_RESET, 1);
}

static int64_t reset_off_alarm_callback(alarm_id_t id, void *user_data) {
    (void)id;
    (void)user_data;
    reset_off_requested = true;
    return 0;
}

static void dump_trace(void) {
    for (int i = 0; i < di; i++) {
        uint64_t d = ((uint64_t)dump_high[i] << 32) | dump_low[i];
        int lds = (d & (1ull << PIN_LDS)) ? 1 : 0;
        int uds = (d & (1ull << PIN_UDS)) ? 1 : 0;
        int rw = (d & (1ull << PIN_RW)) ? 1 : 0;
        int ase = (d & (1ull << PIN_AS)) ? 1 : 0;
        uint32_t adrs = (uint32_t)(((d >> 16) & 0x7FFFFFu) * 2u);
        unsigned u = (unsigned)((d >> 8) & 0xFFu);
        unsigned l = (unsigned)(d & 0xFFu);
        printf("%04d U:%d L:%d RW:%d AS:%d %06lX %02X-%02X\n",
               i, uds, lds, rw, ase, (unsigned long)adrs, u, l);
        sleep_ms(1);
    }
}


// ================= shell (R2.6b, 2026-12-05) =================
// 起動直後と uart_task 脱出 (Ctrl-\ / SYSTEM) の後にここへ来る。
// 純プロンプト制: ブートメニューと自動起動は廃止 (Kyo 決定
// 2026-12-05)。プロンプトは選択スロット表示 "<slot>> "、
// コマンド行入力 (DIR / LOAD / NAME / KILL / E M R V / G / S /
// Q / HELP / "n:" 切替)。旧単キーは 1 文字コマンドとして存続。
// 設計: redesign-r26b-dosbasic-skin-design-2026-12-05.md。
//
// Core1 (bus_emu) は uart_task 脱出時に exit_flag で止まって
// いるので、このループの間 tape statics と PSRAM へ Core0 から
// 触ってよい (シェル動作中は 68K 停止、競合なし)。

// === portable block: bsd_sum + uudecode (host test で検証する) ===
typedef void (*uud_sink_t)(uint8_t b, void *ctx);

// uuencode のストリームデコーダ。1 文字ずつ食わせ、復号バイトを
// sink へ流す。begin/end 行は読み飛ばす。長さ 0 の行 (` または
// 先頭スペース) か、expected バイト出揃った行頭で done になる。
typedef struct {
    int state;          // 0=行頭, 1=グループ読み, 2=行末待ち, 3=行読み飛ばし
    int line_left;      // この行で出す残りバイト数
    uint8_t grp[4];
    int ng;             // グループ内の文字数
    uint32_t emitted;   // 出した合計バイト数
    uint32_t expected;  // 0 = 不明。それ以外は完了判定に使う
    bool done;
} uud_t;

static void uud_init(uud_t *u) {
    memset(u, 0, sizeof *u);
}

static void uud_feed(uud_t *u, char ch, uud_sink_t sink, void *ctx) {
    uint8_t c = (uint8_t)ch;
    if (u->done) {
        return;
    }
    switch (u->state) {
    case 0:  // 行頭
        if (c == '\r' || c == '\n') {
            return;  // 空行
        }
        if (u->expected != 0 && u->emitted >= u->expected) {
            u->done = true;
            return;
        }
        if (c == '`') {  // 長さ 0 行 = データ終わり
            u->done = true;
            u->state = 3;
            return;
        }
        if (c < ' ' || c > '_') {  // "begin "/"end" 等の行
            u->state = 3;
            return;
        }
        u->line_left = (int)c - ' ';
        if (u->line_left == 0) {
            u->done = true;
            return;
        }
        u->ng = 0;
        u->state = 1;
        return;
    case 1:  // グループ読み (4 文字 -> 3 バイト)
        if (c == '\n') {  // 短い行: 行頭へ復帰 (最終照合で弾く)
            u->state = 0;
            return;
        }
        if (c == '\r') {
            return;
        }
        u->grp[u->ng++] = (uint8_t)((c - ' ') & 63);
        if (u->ng == 4) {
            uint8_t b0 = (uint8_t)((u->grp[0] << 2) | (u->grp[1] >> 4));
            uint8_t b1 = (uint8_t)((u->grp[1] << 4) | (u->grp[2] >> 2));
            uint8_t b2 = (uint8_t)((u->grp[2] << 6) | u->grp[3]);
            int emit = u->line_left >= 3 ? 3 : u->line_left;
            if (emit > 0) { sink(b0, ctx); u->emitted++; }
            if (emit > 1) { sink(b1, ctx); u->emitted++; }
            if (emit > 2) { sink(b2, ctx); u->emitted++; }
            u->line_left -= emit;
            u->ng = 0;
            if (u->line_left == 0) {
                u->state = 2;
            }
        }
        return;
    case 2:  // 行末待ち
        if (c == '\n') {
            u->state = 0;
        }
        return;
    default:  // 3: 行読み飛ばし
        if (c == '\n') {
            u->state = 0;
        }
        return;
    }
}
// === end portable block ===

typedef struct {
    const uint8_t *data;  // NULL = PC から流し込み済み (memory に既にある)
    size_t len;
    const char *name;
    char key;
    long sum;             // BSD sum of the baked image; 0 = not stamped
    const char *rev;      // revision label; NULL = not stamped
} image_t;

static image_t img_m, img_r, img_v, img_e, img_pc;
static const image_t *current_image;
static int cur_slot = 0;  // 選択スロット (プロンプト表示)

// 目録 COM 行から起動イメージを構成する。ペイロードは COM ヘッダ
// 16 バイトの後ろ (data+16)、長さと sum はペイロード分 (ピン数字は
// 従来の .bin と同一)。名前は目録名 (例 "BASIC.COM")。行が無い、
// または COM でない場合は空イメージにして起動を止めない。
static image_t cat_com_image(const char *name, char key) {
    const flash_cat_entry_t *e = cat_find(name);
    if (e && e->type == FC_TYPE_COM && e->data && e->len >= 16u) {
        uint32_t plen = e->payload_len;
        if (plen > e->len - 16u) {
            plen = e->len - 16u;
        }
        const char *rev = (e->rev && e->rev[0]) ? e->rev : NULL;
        return (image_t){ e->data + 16, (size_t)plen, e->name, key,
                          (long)e->payload_sum, rev };
    }
    return (image_t){ NULL, 0, name, key, 0, NULL };
}

static void images_init(void) {
    if (TEST_SELECT == 5) {
        img_e = cat_com_image("EHBASIC.COM", 'E');
    } else {
        // TEST_SELECT 1-4 は test 配列経路を残す。
        size_t len = 0;
        const char *name = "";
        const uint8_t *e = selected_test(&len, &name);
        img_e = (image_t){ e, len, name, 'E', 0, NULL };
    }
    img_m = cat_com_image("MSBASIC.COM", 'M');
    img_r = cat_com_image("BASIC.COM", 'R');
    img_v = cat_com_image("RVM.COM", 'V');
    img_pc = (image_t){ NULL, 0, "PC IMAGE", 0, 0, NULL };
    current_image = &img_e;
    // 目録全件をテープ写像へ写す: SLOT 8+i の長さ・sum・名前。
    // CMD4 名前読みと LEN/SUM 読みはこの SRAM 写しが答える。
    for (uint32_t i = 0; i < FLASH_CATALOG_COUNT; i++) {
        uint32_t slot = TAPE_PSRAM_SLOTS + i;
        tape_rp[slot] = 0;
        tape_wp[slot] = flash_catalog[i].len;  // 長さは SRAM 側に持つ
        slot_sum[slot] = flash_catalog[i].sum;
        if (flash_catalog[i].name) {
            strncpy(tape_name[slot], flash_catalog[i].name, NAME_MAX);
            tape_name[slot][NAME_MAX] = '\0';
            tape_name_len[slot] = (uint32_t)strlen(tape_name[slot]);
        }
    }
}

static int cmd_getchar(void) {
    for (;;) {
        int ch = getchar_timeout_us(10000);
        if (ch >= 0) {
            return ch;
        }
    }
}

static void cmd_read_line(char *buf, size_t cap) {
    size_t n = 0;
    for (;;) {
        int ch = cmd_getchar();
        if (ch == '\r' || ch == '\n') {
            putchar_raw('\n');
            stdio_flush();
            break;
        }
        if (ch == 0x03) {  // Ctrl-C: 行を捨てる
            printf("^C\n");
            n = 0;
            break;
        }
        if (ch == 0x1C) {  // Ctrl-\\: シェルでは無意味、無視
            continue;
        }
        if (ch == 0x08 || ch == 0x7F) {
            if (n > 0) {
                n--;
                printf("\b \b");
                stdio_flush();
            }
            continue;
        }
        if (ch < 0x20 || ch > 0x7E) {
            continue;  // 制御文字は受け付けない
        }
        if (n + 1 < cap) {
            buf[n++] = (char)ch;
            putchar_raw(ch);
            stdio_flush();
        }
    }
    buf[n] = '\0';
}

typedef struct {
    uint8_t *dst;
    size_t cap;
    size_t n;
} load_ctx_t;

static void load_sink(uint8_t b, void *vctx) {
    load_ctx_t *c = (load_ctx_t *)vctx;
    if (c->n < c->cap) {
        c->dst[c->n] = b;
    }
    c->n++;
}

// --- filespec (R2.6b): "n" / "n:name" / "name" ---
// 名前は ASCII 1-16 字 (A-Z a-z 0-9 . _ -)、大文字化して返す。
// BASIC 側 FSPEC と同じ文法・同じ検証。
static bool copy_name(const char *s, char *out) {
    size_t n = strlen(s);
    if (n == 0 || n > NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
               || (c >= '0' && c <= '9')
               || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
        out[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    out[n] = '\0';
    return true;
}

// 戻り値 false = 文法エラー。slot_out = -1 は「指定なし」、
// name_out 空文字列は「名前なし」。
static bool parse_filespec(const char *s, int *slot_out, char *name_out) {
    *slot_out = -1;
    name_out[0] = '\0';
    if (!*s) {
        return true;
    }
    const char *p = s;
    int nd = 0;
    int val = 0;
    while (*p >= '0' && *p <= '9') {
        val = val * 10 + (*p - '0');
        nd++;
        p++;
    }
    if (nd > 0 && *p == '\0') {  // "n"
        if (nd > 2 || val >= (int)TAPE_VALID_SLOTS) {
            return false;
        }
        *slot_out = val;
        return true;
    }
    if (nd > 0 && *p == ':') {  // "n:name"
        if (nd > 2 || val >= (int)TAPE_VALID_SLOTS) {
            return false;
        }
        *slot_out = val;
        return copy_name(p + 1, name_out);
    }
    return copy_name(s, name_out);  // "name"
}

static int lookup_name(const char *name) {
    for (uint32_t i = 0; i < TAPE_VALID_SLOTS; i++) {
        if (tape_name[i][0] && strcmp(tape_name[i], name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

// LOAD コマンド。宛先スロット (slot < 0 は $0 へイメージとして)。
// 先に "<バイト数10進> <BSD sum 16進> [名前]" のヘッダ行を受け、
// 続く uuencode を復号しながら置き、バイト数と sum で照合する。
// 名前の優先順位: コマンド行の名前 > ヘッダの名前 > 消去。
static void cmd_load(int slot, const char *name) {
    char line[80];
    if (slot >= 0) {
        printf("LOAD TO SLOT %d%s%s\n", slot,
               name[0] ? ":" : "", name);
    } else {
        printf("LOAD TO $0 (IMAGE)\n");
    }
    printf("header: <count-dec> <sum-hex> [name], then uuencode data\n> ");
    stdio_flush();
    cmd_read_line(line, sizeof line);
    char *end = NULL;
    unsigned long count = strtoul(line, &end, 10);
    if (end == line) {
        printf("NG: bad header\n");
        return;
    }
    unsigned long sum = strtoul(end, &end, 16);
    char hdr_name[NAME_MAX + 1] = "";
    while (*end == ' ') {
        end++;
    }
    if (*end) {
        char *sp = strchr(end, ' ');
        if (sp) {
            *sp = '\0';
        }
        if (!copy_name(end, hdr_name)) {
            printf("NG: bad name in header\n");
            return;
        }
    }
    size_t cap = slot >= 0 ? (size_t)TAPE_SIZE : (size_t)MEMORY_SIZE;
    if (count == 0 || count > cap) {
        printf("NG: bad count\n");
        return;
    }
    load_ctx_t ctx = {
        slot >= 0 ? (uint8_t *)(TAPE_PSRAM + (size_t)slot * TAPE_SIZE)
                  : memory,
        cap, 0
    };
    uud_t u;
    uud_init(&u);
    u.expected = (uint32_t)count;
    while (!u.done) {
        int ch = cmd_getchar();
        uud_feed(&u, (char)ch, load_sink, &ctx);
        if (ctx.n > count + 8192u) {
            break;  // 暴走ガード
        }
    }
    uint16_t s = 0;
    for (unsigned long i = 0; i < count && i < ctx.n; i++) {
        s = bsd_sum_update(s, ctx.dst[i]);
    }
    if (ctx.n != count || s != (uint16_t)sum) {
        printf("NG: got %u bytes, sum %04X (want %lu bytes, sum %04lX)\n",
               (unsigned)ctx.n, s, count, sum & 0xFFFFu);
        if (slot >= 0) {
            tape_rp[slot] = 0;
            tape_wp[slot] = 0;  // 中途半端な内容を有効にしない
            slot_sum[slot] = 0;
            tape_name[slot][0] = '\0';
            tape_name_len[slot] = 0;
            printf("slot %d cleared\n", slot);
        }
        return;
    }
    if (slot >= 0) {
        tape_rp[slot] = 0;
        tape_wp[slot] = (uint32_t)count;
        slot_sum[slot] = s;
        const char *nm = name[0] ? name : hdr_name;
        strcpy(tape_name[slot], nm);  // どちらも無ければ名前消去
        tape_name_len[slot] = (uint32_t)strlen(nm);
    } else {
        current_image = &img_pc;
        img_pc.len = (size_t)count;
    }
    printf("OK: %lu bytes, sum %04X\n", count, s);
}


// Print one image's identity: name, byte count, and (when stamped)
// its BSD sum and revision. Used by the boot list, the Load lines and
// the S command so any screenshot pins the exact baked generation.
static void print_image_id(const image_t *im) {
    printf("%s: %lu bytes", im->name, (unsigned long)im->len);
    if (im->sum != 0) {
        printf(", sum %ld", im->sum);
    }
    if (im->rev != NULL) {
        printf(", rev %s", im->rev);
    }
}

static void print_load_line(const image_t *im) {
    printf("Load ");
    print_image_id(im);
    printf("\n");
}

static void print_image_list(void) {
    printf("IMAGES:\n");
    printf("[M] "); print_image_id(&img_m); printf("\n");
    printf("[R] "); print_image_id(&img_r); printf("\n");
    printf("[V] "); print_image_id(&img_v); printf("\n");
    {
        // slot7 unit 行は目録 ASCIIART.UNT 行の len/sum (書式維持)。
        const flash_cat_entry_t *u = cat_find("ASCIIART.UNT");
        printf("    slot7 unit: %d bytes, sum %04X\n",
               u ? (int)u->len : 0, u ? (unsigned)u->sum : 0u);
    }
    printf("[E] "); print_image_id(&img_e); printf("\n");
}

// DIR のカタログ本体。BASIC の FILES と同じ書式。目録範囲外の
// スロット行は出さない (書式の DOS 化は Step2)。
static void print_catalog(void) {
    for (uint32_t i = 0; i < TAPE_VALID_SLOTS; i++) {
        uint32_t len = slot_length(i);
        printf("%2lu %-17s%7lu %s", (unsigned long)i,
               tape_name[i][0] ? tape_name[i] : "-",
               (unsigned long)len,
               i >= TAPE_PSRAM_SLOTS ? "R-" : "RW");
        if (len > 0) {
            printf(" %04X", (unsigned)slot_sum[i]);
        }
        printf("\n");
    }
}

static void cmd_status(void) {
    printf("IMAGE: ");
    print_image_id(current_image);
    printf(" (%c)\n", current_image->key ? current_image->key : '-');
    printf("CURRENT SLOT: %d\n", cur_slot);
    print_catalog();
    printf("MC68K_CLK: %lu Hz, SYS: %lu Hz\n",
           (unsigned long)MC68K_CLK,
           (unsigned long)clock_get_hz(clk_sys));
}

static void print_help(void) {
    printf("DIR            catalog of all slots\n");
    printf("LOAD [spec]    receive into slot (spec: n / n:name / name;\n");
    printf("               empty = current slot; $0 = image)\n");
    printf("NAME spec      name a slot (name / n:name)\n");
    printf("KILL spec      empty a PSRAM slot and clear its name\n");
    printf("n:             select current slot (bare n works too)\n");
    printf("E M R V        run EhBASIC / MS-BASIC / R2.7 / RVM\n");
    printf("G              re-run current image (tape preserved)\n");
    printf("S              status    Q  park    HELP  this list\n");
}


// true = current_image を実行する。false = Q (従来パークへ)。
// プロンプトは選択スロット "<slot>> "。旧単キーは 1 文字
// コマンドとして存続する (E/M/R/V/G/S/Q、L は LOAD の別名)。
static bool shell_loop(void) {
    char line[80];
    for (;;) {
        printf("%d> ", cur_slot);
        stdio_flush();
        cmd_read_line(line, sizeof line);
        // 動詞と引数に割る
        char *verb = line;
        while (*verb == ' ') {
            verb++;
        }
        char *arg = verb;
        while (*arg && *arg != ' ') {
            arg++;
        }
        if (*arg) {
            *arg++ = '\0';
            while (*arg == ' ') {
                arg++;
            }
        }
        char *tail = arg + strlen(arg);
        while (tail > arg && tail[-1] == ' ') {
            *--tail = '\0';
        }
        if (!*verb) {
            continue;
        }
        for (char *p = verb; *p; p++) {
            if (*p >= 'a' && *p <= 'z') {
                *p = (char)(*p - 'a' + 'A');
            }
        }
        // "n:" / 裸の "n": 選択スロット切替
        {
            int slot;
            char name[NAME_MAX + 1];
            size_t vl = strlen(verb);
            bool colon = vl > 1 && verb[vl - 1] == ':';
            if (colon) {
                verb[vl - 1] = '\0';
            }
            if (parse_filespec(verb, &slot, name) && slot >= 0
                    && !name[0] && !*arg) {
                cur_slot = slot;
                continue;
            }
            if (colon) {
                verb[vl - 1] = ':';
            }
        }
        if (strcmp(verb, "DIR") == 0) {
            print_catalog();
        } else if (strcmp(verb, "S") == 0) {
            cmd_status();
        } else if (strcmp(verb, "HELP") == 0) {
            print_help();
        } else if (strcmp(verb, "LOAD") == 0 || strcmp(verb, "L") == 0) {
            if (strcmp(arg, "$0") == 0) {
                cmd_load(-1, "");
                continue;
            }
            int slot;
            char name[NAME_MAX + 1];
            if (!parse_filespec(arg, &slot, name)) {
                printf("Bad filespec\n");
                continue;
            }
            if (slot < 0 && name[0]) {
                slot = lookup_name(name);  // 既存名はそのスロットへ
            }
            if (slot < 0) {
                slot = cur_slot;  // 新規名は選択スロットへ
            }
            if (slot >= (int)TAPE_PSRAM_SLOTS) {
                printf("FLASH slot is read-only\n");
                continue;
            }
            cmd_load(slot, name);
        } else if (strcmp(verb, "NAME") == 0) {
            int slot;
            char name[NAME_MAX + 1];
            if (!parse_filespec(arg, &slot, name) || !name[0]) {
                printf("Bad filespec\n");
                continue;
            }
            if (slot < 0) {
                slot = cur_slot;
            }
            strcpy(tape_name[slot], name);
            tape_name_len[slot] = (uint32_t)strlen(name);
        } else if (strcmp(verb, "KILL") == 0) {
            int slot;
            char name[NAME_MAX + 1];
            if (!*arg || !parse_filespec(arg, &slot, name)) {
                printf("Bad filespec\n");
                continue;
            }
            if (slot < 0) {
                slot = lookup_name(name);
                if (slot < 0) {
                    printf("File not found\n");
                    continue;
                }
            } else if (name[0] && tape_name[slot][0]
                    && strcmp(tape_name[slot], name) != 0) {
                printf("Name mismatch\n");
                continue;
            }
            if (slot >= (int)TAPE_PSRAM_SLOTS) {
                printf("FLASH slot is read-only\n");
                continue;
            }
            tape_rp[slot] = 0;
            tape_wp[slot] = 0;
            slot_sum[slot] = 0;
            tape_name[slot][0] = '\0';
            tape_name_len[slot] = 0;
        } else if (strcmp(verb, "E") == 0) {
            current_image = &img_e;
            return true;
        } else if (strcmp(verb, "M") == 0) {
            current_image = &img_m;
            return true;
        } else if (strcmp(verb, "R") == 0) {
            current_image = &img_r;
            return true;
        } else if (strcmp(verb, "V") == 0) {
            if (tape_wp[7] == 0) {
                // 空のときだけ目録 ASCIIART.UNT を仕込む (ユーザの
                // ユニットは保持する)。
                const flash_cat_entry_t *u = cat_find("ASCIIART.UNT");
                if (u && u->data) {
                    memcpy((void *)(TAPE_PSRAM + 7u * TAPE_SIZE),
                           u->data, (size_t)u->len);
                    tape_rp[7] = 0;
                    tape_wp[7] = u->len;
                    slot_sum[7] = slot_bsd_sum(7);
                    strncpy(tape_name[7], u->name, NAME_MAX);
                    tape_name[7][NAME_MAX] = '\0';
                    tape_name_len[7] = (uint32_t)strlen(tape_name[7]);
                }
            }
            current_image = &img_v;
            return true;
        } else if (strcmp(verb, "G") == 0) {
            return true;
        } else if (strcmp(verb, "Q") == 0) {
            return false;
        } else {
            printf("Bad command or file name\n");
        }
        stdio_flush();
    }
}


// Core1 を作り直して current_image を走らせる (uart_task まで)。
static void rerun_current(void) {
    if (current_image->data != NULL) {
        print_load_line(current_image);
        load_to_memory(current_image->data, current_image->len, 0x0000);
    } else {
        printf("Run %s (already in memory)\n", current_image->name);
    }
    printf("RESET-ON\n");
    gpio_put(PIN_RESET, 0);
    sleep_ms(1);
    printf("ROMエミュレータ起動 - Core1\n");
    clk_start();
    multicore_reset_core1();
    multicore_launch_core1(bus_emu);
    sleep_ms(1);
    reset_alarm_id = add_alarm_in_ms(2000, reset_off_alarm_callback, NULL, false);
    if (reset_alarm_id < 0) {
        panic("Failed to schedule RESET-OFF alarm");
    }
    uart_task();
}

int main(void) {
    vreg_set_voltage(VREG_VOLTAGE_1_30);
    sleep_ms(10);
    uint32_t qmi_m1_before = 0, qmi_m1_after = 0;
    set_sys_clock_khz(300000, true);  // (b) QMI 300 MHz trial: raise, then rescale M1 below
    // hardware_psram auto-init computed QMI M1_TIMING at the 150 MHz
    // boot clock. Every field rescaled here is denominated in
    // sys-clock units, so doubling clk_sys means doubling each field
    // to keep the exact waveform of the proven 150 MHz configuration:
    // CLKDIV 2->4 (SCK stays 75 MHz), RXDELAY 2->4 (sample point
    // stays ~6.7 ns), MIN_DESELECT 2->4, MAX_SELECT 18->36 (CS limit
    // stays 7.68 us). Other fields (COOLDOWN/PAGEBREAK/SELECT_*) are
    // not read-sampling or minimum-time parameters; left as computed.
    // Expected: M1_TIMING 0x60242202 -> 0x60484404 (printed at banner).
    {
        uint32_t m1 = qmi_hw->m[1].timing;
        qmi_m1_before = m1;
        uint32_t m1n = m1 & ~(QMI_M1_TIMING_CLKDIV_BITS | QMI_M1_TIMING_RXDELAY_BITS
                            | QMI_M1_TIMING_MIN_DESELECT_BITS | QMI_M1_TIMING_MAX_SELECT_BITS);
        m1n |= (((m1 & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB) * 2)
               << QMI_M1_TIMING_CLKDIV_LSB;
        m1n |= (((m1 & QMI_M1_TIMING_RXDELAY_BITS) >> QMI_M1_TIMING_RXDELAY_LSB) * 2)
               << QMI_M1_TIMING_RXDELAY_LSB;
        m1n |= (((m1 & QMI_M1_TIMING_MIN_DESELECT_BITS) >> QMI_M1_TIMING_MIN_DESELECT_LSB) * 2)
               << QMI_M1_TIMING_MIN_DESELECT_LSB;
        m1n |= (((m1 & QMI_M1_TIMING_MAX_SELECT_BITS) >> QMI_M1_TIMING_MAX_SELECT_LSB) * 2)
               << QMI_M1_TIMING_MAX_SELECT_LSB;
        qmi_hw->m[1].timing = m1n;
        qmi_m1_after = m1n;
        volatile uint8_t dummy = *(volatile uint8_t *)0x15000000u;  // settle: dummy PSRAM read
        (void)dummy;
    }

    stdio_init_all();

    for (uint pin = 0; pin < 16; pin++) {
        pin_input_pullup(pin);
    }
    for (uint pin = 16; pin <= 38; pin++) {
        pin_input_pullup(pin);
    }
    pin_input_pullup(PIN_LDS);
    pin_input_pullup(PIN_UDS);
    pin_input_pullup(PIN_RW);
    pin_input_pullup(PIN_AS);
    pin_output_low(PIN_DTACK);
    pin_output_low(PIN_RESET);
    clk_start();

    absolute_time_t usb_deadline = make_timeout_time_ms(2000);
    while (!stdio_usb_connected() && !time_reached(usb_deadline)) {
        sleep_ms(10);
    }

    printf("EMUC68000-PGA2350B Rev1.0\n");
    printf("FW: %s\n", FW_REV);
    printf("ACIAD: %06X, ACIAC: %06X\n", ACIAD, ACIAC);
    printf("TAPED: %06X, TAPE: %u slots x %u Byte (PSRAM 0-7 + FLASH catalog %u files)\n", TAPE_BASE, TAPE_VALID_SLOTS, TAPE_SIZE, FLASH_CATALOG_COUNT);
    printf("MEMORY: %d Byte\n", MEMORY_SIZE);
    printf("Start..\n");
    printf("QMI M1_TIMING: %08X -> %08X (300 MHz rescale)\n",
           (unsigned)qmi_m1_before, (unsigned)qmi_m1_after);
    images_init();
    print_image_list();
    // shell (R2.6b): 純プロンプト制。起動直後からシェルで、
    // イメージ起動は E/M/R/V/G コマンド。Ctrl-\ / SYSTEM 脱出の
    // たびにここへ戻り、Q を受けたときだけ従来のパークへ落ちる。
    for (;;) {
        if (reset_alarm_id >= 0) {
            cancel_alarm(reset_alarm_id);
            reset_alarm_id = -1;
        }
        reset_off_requested = false;
        printf("RESET-ON\n");
        gpio_put(PIN_RESET, 0);
        sleep_ms(500);
        printf("CLK-OFF\n");
        clk_stop();
        if (!shell_loop()) {
            break;
        }
        rerun_current();
    }


    if (true) {
        dump_trace();
    }
    printf("END\n");
    while (true) {
        tight_loop_contents();
        sleep_ms(1000);
    }
}
