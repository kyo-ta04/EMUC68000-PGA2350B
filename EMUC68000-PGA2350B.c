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
#include "com_verify.h"     // .COM header verification (pure part, host-testable)
#include "shell_core.h"     // R2.8 shell pure parts (names/filespecs/search/DIR/uudecode/line edit)
#include "aux_regs.h"       // R2.8 aux register window $80E10C-F (RVMCTL/RVMSTAT/TAILLEN/TAILDAT)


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
//   $80E10C RVMCTL(R,UDS) / RVMSTAT(R/W,LDS)   (aux 窓、R2.8 Step3)
//   $80E10E TAILLEN(R/W,UDS) / TAILDAT(R,LDS)  (aux 窓、R2.8 Step3)
// aux 窓 ($80E10C-F) は RVM の AUTO/VERBOSE・終了 STAT・コマンド
// テールの受け渡し口で、実体とアクセサは aux_regs.h (設計 §7)。
// RVMCTL: bit0=AUTO bit1=VERBOSE (W 無視)。RVMSTAT: W 0/1/2 =
// STAT 設定＋退出、他無視。TAILLEN: R 長さ0-126、W カーソル
// リセット。TAILDAT: R 次バイト (末尾以降0)、W 無視。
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
#define FW_REV "r28-2026-12-08k4"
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
// B: 非表示フラグ (シェル DEL が立てる)。CMD4 マスク (Step5) が
// バス周期内で参照するため、シェル状態部ではなくここで定義する。
static bool b_hidden[FLASH_CATALOG_MAX];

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
// images_init が写してある)。ただしシェルで非表示化した B:
// ファイルは CMD 4 でも名前長0+空バッファ読みに落とす (Step5。
// FILES/名前解決から消すため。数値指定の DATA 読みは不変)。
// CMD 3 (名前消去) と CMD 6 (登録開始)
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
        if (tape_is_flash() &&
            b_hidden[tape_slot - TAPE_PSRAM_SLOTS]) {
            // 非表示 B: ファイルは CMD4 からも見せない (Step5):
            // 名前長0とし、NAMEDAT 読みは空バッファ読みに落として
            // 名前バイトを漏らさない (残存 name_buf も消す)。
            // フラグ参照のみで O(1)。DATA 経路は不変。
            name_from_slot = false;
            name_len = 0;
            name_buf[0] = '\0';
            name_stat = 0;
        } else {
            name_from_slot = true;
            name_stat = (uint8_t)tape_name_len[tape_slot];
        }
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

// 目録帯 DATA 読みの SRAM ラインキャッシュ (FW k、2026-12-08)。
// DTACK は常時アサート (ウェイトなし) のため、バス周期内の
// サービスは 68K のサンプル時点までにデータを駆動しなければ
// ならない。目録データは XIP FLASH 上にあり、キャッシュミスの
// フィル遅延が 4 MHz でサンプル時点を外して 8 バイトに
// 1 バイト化ける実機不良が出た (3 MHz では正常)。8 バイト
// ラインを SRAM に写して返せば、フィル遅延を払うのはライン
// 先頭の読みだけになる (先頭読みのフィルは従来も間に合って
// いた)。アイドル周期での先読みは FW k で試したが、ポーリング
// 周期を伸ばして次のバスサービスの開始を遅らせ、命令フェッチ
// が化けてハングしたため FW k2 で撤去した。キーは絶対 FLASH
// アドレスで、目録は
// 不変なのでスロット切替・巻き戻しでも古い行は返らない
// (念のため select/rewind でも無効化する)。ライン末尾が
// ファイル終端を超えて読む分は FLASH 上の後続バイトで、
// EOF 判定が先に効くため返されることはない。
static uint32_t cat_line_w[2];
// ホストテスト (64 ビット) でもポインタを切り捨てないため
// uintptr_t で持つ (ターゲットでは uint32_t と同幅)。
static uintptr_t cat_line_base = UINTPTR_MAX;  // cat_line[0] の FLASH アドレス

// フィルは 32 ビットロード 2 回で行う (FW k3)。memcpy は
// 呼び出しとループで遅く、ライン先頭読みのサービス予算を
// 超えて先頭バイト自体が化けた (k2 実機)。ワードロードは
// 従来のバイトロード (ミス時はフィル待ち) と同等の遅延で、
// 2 ワード目は同一ラインのヒットになる。
static inline void cat_line_fill(uintptr_t base) {
    cat_line_w[0] = *(const uint32_t *)(uintptr_t)base;
    cat_line_w[1] = *(const uint32_t *)(uintptr_t)(base + 4u);
    cat_line_base = base;
}

static inline uint8_t tape_read_data(void) {
    if (tape_rp[tape_slot] >= tape_wp[tape_slot]) {
        return 0;  // D1: EOF は $00 を返し、RP は進めない
    }
    uint8_t r;
    if (tape_slot < TAPE_PSRAM_SLOTS) {
        r = TAPE_PSRAM[tape_slot * TAPE_SIZE + tape_rp[tape_slot]];
    } else {
        // 目録帯は表引き1回でデータポインタを得る。tape_slot は
        // tape_select で目録範囲内に限られ、範囲外スロットは
        // tape_wp=0 で上の EOF 判定に落ちる。バイト自体は
        // SRAM ラインキャッシュから返す (FW k)。
        uintptr_t addr =
            (uintptr_t)flash_catalog[tape_slot - TAPE_PSRAM_SLOTS].data +
            tape_rp[tape_slot];
        uintptr_t base = addr & ~(uintptr_t)7u;
        if (base != cat_line_base) {
            cat_line_fill(base);
        }
        r = ((const uint8_t *)cat_line_w)[addr & 7u];
    }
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
        cat_line_base = UINTPTR_MAX;  // FW k: 念のためラインキャッシュ無効化
    } else {
        tape_error = true;  // D3: 範囲外はエラーを立て、選択は変えない
    }
}

static inline void tape_command(uint8_t v) {
    tape_error = false;  // D4: まずクリア
    if (v == 1u) {
        tape_rp[tape_slot] = 0;  // 巻き戻し
        cat_line_base = UINTPTR_MAX;  // FW k: 念のためラインキャッシュ無効化
    } else if (v == 2u) {
        if (tape_is_flash()) {
            tape_error = true;  // FLASH は消せない
        } else {
            tape_wp[tape_slot] = 0;  // 新規テープ
            tape_rp[tape_slot] = 0;
            slot_sum[tape_slot] = 0;
            cat_line_base = UINTPTR_MAX;  // FW k: 同上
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
                // I/O 窓内オフセット。ACIA 判定 (下) を即値比較
                // 1回にするため、窓基準で差分を保持する
                // (ACIA $E000 / TAPE $E100。Step2 比で ACIA 経路
                // +1 命令だった定数ロードの回避)。
                uint32_t io = adrs - 0x800000u;
                if ((adrs & 0x800000u) == 0u) {
                    goto bus_memory;
                } else if ((io - (TAPE_BASE - 0x800000u)) <= 14u) {
                    // TAPE+aux アクセス。符号なし差分比較1回で
                    // $80E100-$80E10E を判定 (TAPE_BASE 未満は
                    // 差分が巨大値になり外れる。ACIA $80E000 も
                    // 同様に外れて次の判定へ進む)。
                    uint32_t reg = io - (TAPE_BASE - 0x800000u);
                    // 0,2,4,6,8,10,12,14 (ワード単位)
                    if (rw) {           //  READ TAPE
                        // テープ読みだけ DTACK ウェイトを入れる
                        // (FW k4)。目録 DATA 読みの XIP フィル
                        // 遅延はノーウエイト予算に収まらず、ライン
                        // キャッシュでも先頭読みが化けた。サイクル
                        // 検出直後に DTACK を上げ、データ駆動後に
                        // 下げれば、遅延はウェイトステートで吸収
                        // される。DTACK のサンプル (S4) に間に
                        // 合わなければ従来のノーウエイト動作に
                        // 戻るだけで悪化しない。メモリ/ACIA 経路は
                        // DTACK 常時アサートのまま不変。
                        dtack_high();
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
                            } else if (reg == 12u) {
                                r = aux_rvmctl_read();  // RVMCTL
                            } else if (reg == 14u) {
                                r = aux_taillen_read();  // TAILLEN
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
                            } else if (reg == 12u) {
                                r = aux_rvmstat_read();  // RVMSTAT
                            } else if (reg == 14u) {
                                r = aux_taildat_read();  // TAILDAT
                            }
                            data = (data & 0xFF00u) | r;
                        }
                        data_bus_set_output(uds, lds, data);
                        dtack_low();  // FW k4: データ駆動後にウェイト解除
                        low = (low & ~DATA_MASK) | data;
                    } else {            //  WRITE TAPE
                        if (uds == 0) {
                            uint8_t v = (uint8_t)(data >> 8);
                            // reg0 (DATA 書き) は毎バイトの熱経路
                            // なので先頭の単独判定に置く。残りを
                            // switch に分けることで、全体がジャンプ
                            // テーブル化して reg0 が後段に回るのを
                            // 防ぐ (Step3 初版で +3 命令だった分の回復)。
                            if (reg == 0u) {
                                tape_write_data(v);
                            } else {
                                switch (reg) {
                                case 2u:
                                    tape_select(v);
                                    break;
                                case 8u:
                                    tape_name_command(v);  // NAMECMD
                                    break;
                                case 14u:
                                    aux_tail_reset();  // TAILLEN 書き = カーソルリセット
                                    break;
                                default:
                                    break;
                                }
                            }
                            // STATUS/LEN/RVMCTL は読み取り専用。書き込みは無視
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
                            } else if (reg == 12u) {
                                // RVMSTAT: 0/1/2 = STAT 設定＋退出、他無視
                                if (aux_rvmstat_write(v)) {
                                    exit_flag = true;
                                }
                            }
                            // TAILDAT 書き込みは無視 (予約)
                        }
                    }
                } else if (io != (ACIA_BASE - 0x800000u)) {
                    // ACIA 判定は窓内オフセット $E000 との即値
                    // 比較1回 (定数ロードなし)。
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
        // アイドル周期に仕事を足さないこと (FW k2): ポーリング
        // 周期が伸びると次のバスサービスの開始が遅れ、DTACK
        // ウェイトなしの 4 MHz では命令フェッチが化ける
        // (FW k の先読みで実機ハングを踏んだ)。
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


// ================= shell (R2.8 Step2, 2026-12-08) =================
// 起動直後と uart_task 脱出 (Ctrl-\ / SYSTEM) の後にここへ来る。
// DOS 寄せシェル: A:=PSRAM (スロット0-7)、B:=FLASH 目録。
// プロンプトは "A> "/"B> " (PROMPT SLOT のベンチ顔では現行の
// "<slot>> ")。動詞一式・裸ファイル名起動・行編集 (履歴付き) は
// shell_core.h の純粋部品を駆動する形で Core0 に実装する。
// テール/AUTO のバス配線 (aux 窓 $80E10C-F) は Step3 で実施
// (aux_regs.h + bus_emu の reg12/14)。COMPILE/BUILD パイプ
// ラインは Step3 の残り。
// 設計: redesign-r28-shell-design-2026-12-08.md §1-§3、§7。
//
// Core1 (bus_emu) は uart_task 脱出時に exit_flag で止まって
// いるので、このループの間 tape statics と PSRAM へ Core0 から
// 触ってよい (シェル動作中は 68K 停止、競合なし)。テープ
// レジスタ処理 (tape_* 関数) は不変。

// --- シェル状態 ---
static int cur_drive = SH_DRIVE_A;      // 現在ドライブ (既定 A:)
static bool verify_on = true;           // COM/UNT マジック照合 (既定 ON)
static int shell_path[2] = { SH_DRIVE_A, SH_DRIVE_B };  // -1 = なし
static bool bench_face = false;         // PROMPT SLOT (ベンチ顔)
// B: 揮発オーバーレイ (再起動で目録に戻る)。b_ro 初期 true は
// images_init が入れる (静的ゼロ初期化では false になるため)。
static char b_ov_name[FLASH_CATALOG_MAX][SH_NAME_MAX + 1];
// b_hidden は名前チャンネル部で定義 (CMD4 マスクがバス周期内で参照)。
static bool b_ro[FLASH_CATALOG_MAX];
// テール/AUTO 内部変数 (shell_tail/shell_tail_len/shell_tail_rp/
// shell_auto/shell_verbose/shell_stat) は aux_regs.h へ移設
// (Step3)。起動時に set_tail_ex が設定し、bus_emu が aux 窓
// ($80E10C-F) 経由で 68K へ見せる。
// COMPILE/RUN/BUILD パイプライン状態 (Step3)。起動をまたいで
// 保持し、shell_loop 入口の pipe_on_return が帰還を処理する。
static sh_pipe_state_t pipe_state = SH_PIPE_IDLE;
static bool pipe_build = false;         // BUILD の RUN 連結待ち
static bool pipe_verbose = false;       // 起動時の /V (STAT 行表示)
static int pipe_didx = -1;              // COMPILE 宛先スロット
static char pipe_dst_name[SH_NAME_MAX + 1];
static char pipe_tail_raw[80];          // BUILD の RUN 段テール (生)

// コマンドごとのスナップショット (静的バッファ: Core0 スタック節約)。
static sh_file_t shell_snap[TAPE_VALID_SLOTS];

static bool b_is_modified(void) {
    // 改変印は揮発改名/非表示化が起きたとき (-R 解禁だけでは立てない)。
    for (uint32_t i = 0; i < FLASH_CATALOG_COUNT; i++) {
        if (b_ov_name[i][0] || b_hidden[i]) {
            return true;
        }
    }
    return false;
}

static int drive_of_slot(int slot) {
    return slot >= (int)TAPE_PSRAM_SLOTS ? SH_DRIVE_B : SH_DRIVE_A;
}

static char drive_char(int drive) {
    return drive == SH_DRIVE_B ? 'B' : 'A';
}

// A: ファイル種別は拡張子から決める (.UNIT は UNT の別名)。
static uint8_t a_type_from_name(const char *name) {
    const char *dot = strrchr(name, '.');
    if (dot == NULL) {
        return FC_TYPE_DAT;
    }
    if (strcmp(dot, ".COM") == 0) {
        return FC_TYPE_COM;
    }
    if (strcmp(dot, ".UNT") == 0 || strcmp(dot, ".UNIT") == 0) {
        return FC_TYPE_UNT;
    }
    if (strcmp(dot, ".BAS") == 0) {
        return FC_TYPE_BAS;
    }
    return FC_TYPE_DAT;
}

// shell_snap を現状態から作る。A: は tape_name/tape_wp/slot_sum、
// B: は目録＋オーバーレイ (実名は上書き優先)。
static int build_snapshot(void) {
    for (uint32_t i = 0; i < TAPE_VALID_SLOTS; i++) {
        sh_file_t *f = &shell_snap[i];
        f->slot = (uint8_t)i;
        if (i < TAPE_PSRAM_SLOTS) {
            f->drive = SH_DRIVE_A;
            strncpy(f->name, tape_name[i], SH_NAME_MAX);
            f->name[SH_NAME_MAX] = '\0';
            f->len = tape_wp[i];
            f->sum = slot_sum[i];
            f->type = a_type_from_name(f->name);
            f->data = (const uint8_t *)(TAPE_PSRAM + i * TAPE_SIZE);
            f->hidden = 0;
            f->attrib_r = 0;
        } else {
            uint32_t j = i - TAPE_PSRAM_SLOTS;
            const flash_cat_entry_t *e = &flash_catalog[j];
            f->drive = SH_DRIVE_B;
            strncpy(f->name, b_ov_name[j][0] ? b_ov_name[j]
                                             : (e->name ? e->name : ""),
                    SH_NAME_MAX);
            f->name[SH_NAME_MAX] = '\0';
            f->len = e->len;
            f->sum = e->sum;
            f->type = e->type;
            f->data = e->data;
            f->hidden = b_hidden[j] ? 1 : 0;
            f->attrib_r = b_ro[j] ? 1 : 0;
        }
    }
    return (int)TAPE_VALID_SLOTS;
}

// --- エラー文言 (DOS 語彙で統一) ---
static const char *sh_err_msg(int rc) {
    switch (rc) {
    case SH_ERR_INVALID:   return "Invalid file name";
    case SH_ERR_NOT_FOUND: return "File not found";
    case SH_ERR_ACCESS:    return "Access denied";
    case SH_ERR_FULL:      return "Disk full";
    case SH_ERR_DUP:       return "Duplicate file name or file not found";
    case SH_ERR_SELF:      return "File cannot be copied onto itself";
    case SH_ERR_BADCMD:    return "Bad command or file name";
    case SH_ERR_BAS:       return "Bad command or file name";
    case SH_ERR_VERIFY:    return "Bad command or file name";
    default:               return "Bad command or file name";
    }
}

static void print_sh_err(int rc) {
    printf("%s\n", sh_err_msg(rc));
}

// filespec 先頭が A/B 以外のドライブ文字か ("C:..." 形)。
static bool spec_drive_invalid(const char *s) {
    char c = s[0];
    if (c == '\0' || s[1] != ':') {
        return false;
    }
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) {
        return false;
    }
    return c != 'A' && c != 'a' && c != 'B' && c != 'b';
}

// filespec を解釈する。失敗時は文言を出して false。
static bool parse_spec_or_report(const char *s, sh_spec_t *sp) {
    if (spec_drive_invalid(s)) {
        printf("Invalid drive specification\n");
        return false;
    }
    if (sh_has_wildcard(s)) {
        printf("Invalid file name\n");
        return false;
    }
    int rc = sh_parse_filespec(s, (int)TAPE_PSRAM_SLOTS,
                               (int)FLASH_CATALOG_COUNT, sp);
    if (rc != SH_OK) {
        print_sh_err(rc);
        return false;
    }
    return true;
}

// 空白区切りトークン分割 (work を破壊する)。返り値は総数。
static int split_tokens(char *work, char *tok[], int max_tok) {
    int n = 0;
    char *p = work;
    while (*p) {
        while (*p == ' ') {
            p++;
        }
        if (!*p) {
            break;
        }
        if (n < max_tok) {
            tok[n] = p;
        }
        n++;
        while (*p && *p != ' ') {
            p++;
        }
        if (*p) {
            *p++ = '\0';
        }
    }
    return n;
}

static bool tok_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca = (char)(ca - 'a' + 'A');
        if (cb >= 'a' && cb <= 'z') cb = (char)(cb - 'a' + 'A');
        if (ca != cb) {
            return false;
        }
        a++;
        b++;
    }
    return *a == *b;
}

// "/P" 形の単一文字スイッチか。
static bool tok_is_switch(const char *t, char sw) {
    char c;
    if (t[0] != '/' || t[1] == '\0' || t[2] != '\0') {
        return false;
    }
    c = t[1];
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    return c == sw;
}

typedef struct {
    char *file[4];
    int nfile;                  // ファイルトークン総数 (4 超も数える)
    bool sw_p, sw_w, sw_y, sw_v;
    bool bad_switch;
} verb_args_t;

// 動詞引数をファイル/スイッチに分ける (work を破壊する)。
static void parse_verb_args(char *work, verb_args_t *va) {
    char *tok[8];
    int ntok = split_tokens(work, tok, 8);
    memset(va, 0, sizeof *va);
    for (int i = 0; i < ntok && i < 8; i++) {
        const char *t = tok[i];
        if (t[0] == '/') {
            if (tok_is_switch(t, 'P')) {
                va->sw_p = true;
            } else if (tok_is_switch(t, 'W')) {
                va->sw_w = true;
            } else if (tok_is_switch(t, 'Y')) {
                va->sw_y = true;
            } else if (tok_is_switch(t, 'V')) {
                va->sw_v = true;
            } else {
                va->bad_switch = true;
            }
        } else {
            if (va->nfile < 4) {
                va->file[va->nfile] = tok[i];
            }
            va->nfile++;
        }
    }
    if (ntok > 8) {
        va->bad_switch = true;  // 引数過多は一括で弾く
    }
}

// テール設定: "/V" トークンを抜いて shell_verbose へ、残りを
// 空白1個区切りで shell_tail へ (126 字で切り詰め)。
static void set_tail_ex(const char *arg, bool is_auto, bool keep_auto) {
    char work[80];
    char *tok[8];
    int ntok;
    size_t o = 0;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    ntok = split_tokens(work, tok, 8);
    shell_verbose = false;
    shell_tail[0] = '\0';
    for (int i = 0; i < ntok && i < 8; i++) {
        if (tok_is_switch(tok[i], 'V')) {
            shell_verbose = true;
            continue;
        }
        size_t l = strlen(tok[i]);
        if (o > 0 && o < 126) {
            shell_tail[o++] = ' ';
        }
        for (size_t k = 0; k < l && o < 126; k++) {
            shell_tail[o++] = tok[i][k];
        }
    }
    shell_tail[o] = '\0';
    shell_tail_len = (int)o;
    shell_tail_rp = 0;
    if (!keep_auto) {
        shell_auto = is_auto;
    }
    shell_stat = 2;  // 起動時プリセット (帰還判定は Step3)
}

static void set_tail(const char *arg, bool is_auto) {
    set_tail_ex(arg, is_auto, false);
}

// PATH 表示文字列 ("A:;B:" 等)。
static void path_string(char *buf, size_t cap) {
    if (shell_path[1] < 0) {
        snprintf(buf, cap, "%c:", drive_char(shell_path[0]));
    } else {
        snprintf(buf, cap, "%c:;%c:", drive_char(shell_path[0]),
                 drive_char(shell_path[1]));
    }
}

typedef struct {
    const uint8_t *data;  // NULL = PC から流し込み済み (memory に既にある)
    size_t len;
    const char *name;
    char key;
    long sum;             // BSD sum of the baked image; 0 = not stamped
    const char *rev;      // revision label; NULL = not stamped
} image_t;

static image_t img_m, img_r, img_v, img_e, img_pc;
static image_t img_launch;  // 裸名/RUN の COM 起動用 (静的バッファ)
static char img_launch_name[SH_NAME_MAX + 1];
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
    img_launch_name[0] = '\0';
    img_launch = (image_t){ NULL, 0, img_launch_name, 0, 0, NULL };
    current_image = &img_e;
    // B: オーバーレイ初期化 (改名なし・全件表示・読み出し専用)。
    for (uint32_t i = 0; i < FLASH_CATALOG_MAX; i++) {
        b_ov_name[i][0] = '\0';
        b_hidden[i] = false;
        b_ro[i] = true;
    }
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

// 行編集は shell_core の sh_le_t 駆動 (カーソル編集＋履歴)。
// static に保持して履歴をコマンド間で引き継ぐ。プロンプトは
// 呼び出し側が表示済みで、再描画時にここで描き直す。
static sh_le_t shell_le;
static bool shell_le_ready = false;

static void build_prompt(char *buf, size_t cap) {
    if (bench_face) {
        snprintf(buf, cap, "%d>", cur_slot);
    } else {
        snprintf(buf, cap, "%c>", drive_char(cur_drive));
    }
}

// シェル生成の改行は CRLF。printf 経由は Pico stdio が CRLF 化するが
// putchar_raw は素通しのため、改行を出す箇所ではここで明示する
// (LF のみだと受信 CR 設定の端末でプロンプトが階段表示になる)。
// TYPE のファイル内容素通しと PUNCH の printf 経路には適用しない。
static void shell_newline(void) {
    putchar_raw('\r');
    putchar_raw('\n');
}

static void cmd_read_line(const char *prompt, char *buf, size_t cap) {
    if (!shell_le_ready) {
        sh_le_init(&shell_le);
        shell_le_ready = true;
    }
    for (;;) {
        int ch = cmd_getchar();
        int r = sh_le_feed(&shell_le, ch);
        if (r == SH_LE_REDRAW) {
            printf("\r%s", prompt);
            for (int i = 0; i < shell_le.len; i++) {
                putchar_raw(shell_le.buf[i]);
            }
            printf("\x1b[K");
            if (shell_le.cur < shell_le.len) {
                printf("\x1b[%dD", shell_le.len - shell_le.cur);
            }
            stdio_flush();
        } else if (r == SH_LE_ACCEPT) {
            shell_newline();
            stdio_flush();
            size_t n = shell_le.len > 0 ? (size_t)shell_le.len : 0;
            if (n >= cap) {
                n = cap - 1;
            }
            memcpy(buf, shell_le.buf, n);
            buf[n] = '\0';
            shell_le.len = 0;
            shell_le.cur = 0;
            shell_le.buf[0] = '\0';
            return;
        } else if (r == SH_LE_CANCEL) {
            printf("^C\n");
            stdio_flush();
            buf[0] = '\0';
            shell_le.len = 0;
            shell_le.cur = 0;
            shell_le.buf[0] = '\0';
            return;
        }
        // SH_LE_NONE: 表示変化なし (未知キー・Ctrl-\\ 等)
    }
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

// --- シェル補助 (入力ポーリング・ページング・スロット操作・起動) ---

// Ctrl-C のノンブロッキング確認 (TYPE/DUMP の中断用)。
static bool poll_ctrl_c(void) {
    int ch = getchar_timeout_us(0);
    return ch == 0x03;
}

// "-- More --" 停止。継続なら true、Ctrl-C/Q 中止なら false。
static bool more_prompt(void) {
    printf("-- More --");
    stdio_flush();
    int ch = cmd_getchar();
    printf("\r\x1b[K");
    stdio_flush();
    return ch != 0x03 && ch != 'Q' && ch != 'q';
}

typedef struct {
    bool paging;
    int lines;
    bool aborted;
} page_ctx_t;

// sh_format_dir / sh_uu_encode の emit (改行なし1行を受ける)。
static void emit_paged_line(const char *line, void *vctx) {
    page_ctx_t *pc = (page_ctx_t *)vctx;
    if (pc->aborted) {
        return;
    }
    if (pc->paging && pc->lines >= 23) {
        if (!more_prompt()) {
            pc->aborted = true;
            return;
        }
        pc->lines = 0;
    }
    printf("%s\n", line);
    pc->lines++;
}

static void emit_plain_line(const char *line, void *ctx) {
    (void)ctx;
    printf("%s\n", line);
}

// DEL 確認 (1キー読み)。Y/y のみ true。
static bool confirm_delete(const char *disp) {
    printf("Delete %s (Y/N)? ", disp);
    stdio_flush();
    int ch = cmd_getchar();
    if (ch >= 0x20 && ch < 0x7F) {
        putchar_raw(ch);
    }
    shell_newline();
    stdio_flush();
    return ch == 'Y' || ch == 'y';
}

// A: スロット操作 (シェル側の tape statics 書き換え)。
static void a_clear_slot(int slot) {
    tape_rp[slot] = 0;
    tape_wp[slot] = 0;
    slot_sum[slot] = 0;
    tape_name[slot][0] = '\0';
    tape_name_len[slot] = 0;
}

static void a_set_name(int slot, const char *name) {
    strncpy(tape_name[slot], name, NAME_MAX);
    tape_name[slot][NAME_MAX] = '\0';
    tape_name_len[slot] = (uint32_t)strlen(tape_name[slot]);
}

// B: 揮発改名 (オーバーレイ＋SRAM 名前表の写しを同期する)。
static void b_set_name(int bidx, const char *name) {
    strncpy(b_ov_name[bidx], name, SH_NAME_MAX);
    b_ov_name[bidx][SH_NAME_MAX] = '\0';
    a_set_name((int)TAPE_PSRAM_SLOTS + bidx, b_ov_name[bidx]);
}

// A: スロットへファイル内容を写す (名前は呼び出し側で付ける)。
static void a_copy_data(int dst, const sh_file_t *src) {
    memmove((void *)(TAPE_PSRAM + (size_t)dst * TAPE_SIZE),
            src->data, (size_t)src->len);
    tape_rp[dst] = 0;
    tape_wp[dst] = src->len;
    slot_sum[dst] = src->sum;
}

// パターン filespec を解釈する (Step7)。失敗時は文言を出して false。
static bool parse_pattern_or_report(const char *s, sh_pat_t *pt) {
    if (spec_drive_invalid(s)) {
        printf("Invalid drive specification\n");
        return false;
    }
    int rc = sh_parse_pattern_spec(s, pt);
    if (rc != SH_OK) {
        print_sh_err(rc);
        return false;
    }
    return true;
}

// パターン一致スロット一覧 (スナップショット再構築込み)。
// 返り値は一致件数。slots は TAPE_VALID_SLOTS 件分あること。
// スロット番号は操作をまたいでも安定な同一性として使う
// (各件の処理前にスナップショットを作り直す)。
static int collect_pattern_slots(const sh_pat_t *pt, int *slots) {
    int idx[TAPE_VALID_SLOTS];
    int n = build_snapshot();
    int drive = pt->drive >= 0 ? pt->drive : cur_drive;
    int cnt = sh_collect_matches(shell_snap, n, drive, pt->pattern,
                                 idx, (int)TAPE_VALID_SLOTS);
    for (int i = 0; i < cnt && i < (int)TAPE_VALID_SLOTS; i++) {
        slots[i] = shell_snap[idx[i]].slot;
    }
    return cnt;
}

// 読取解決 (失敗時は文言を出して false)。
static bool resolve_read_or_report(const char *tok, int *idx_out) {
    sh_spec_t sp;
    if (!parse_spec_or_report(tok, &sp)) {
        return false;
    }
    int n = build_snapshot();
    int rc = sh_resolve_read(shell_snap, n, &sp, cur_drive, idx_out);
    if (rc != SH_OK) {
        print_sh_err(rc);
        return false;
    }
    return true;
}

// 読取解決 (文言なし)。拡張子補完の候補探し用 (R2.8 hw8)。
static bool resolve_read_quiet(const char *tok, int *idx_out) {
    sh_spec_t sp;
    if (spec_drive_invalid(tok) || sh_has_wildcard(tok)) {
        return false;
    }
    if (sh_parse_filespec(tok, (int)TAPE_PSRAM_SLOTS,
                          (int)FLASH_CATALOG_COUNT, &sp) != SH_OK) {
        return false;
    }
    int n = build_snapshot();
    return sh_resolve_read(shell_snap, n, &sp, cur_drive,
                           idx_out) == SH_OK;
}

// 拡張子なしトークンへ ext を付けた候補で読取解決する。
// ドライブ接頭辞は残る (B:SCOPY -> B:SCOPY.BAS)。拡張子
// あり・数値スロット形 (7 / 7:NAME) には付けない。
static bool resolve_read_with_ext(const char *tok, const char *ext,
                                  int *idx_out) {
    const char *name = tok;
    if (((name[0] >= 'A' && name[0] <= 'Z') ||
         (name[0] >= 'a' && name[0] <= 'z')) && name[1] == ':') {
        name += 2;
    }
    if (!*name || strchr(name, '.') != NULL ||
        strchr(name, ':') != NULL ||
        (name[0] >= '0' && name[0] <= '9')) {
        return false;
    }
    char cand[SH_NAME_MAX + 8];
    size_t tl = strlen(tok), el = strlen(ext);
    if (tl + el >= sizeof cand) {
        return false;
    }
    memcpy(cand, tok, tl);
    memcpy(cand + tl, ext, el + 1);
    return resolve_read_quiet(cand, idx_out);
}

// B: 目録 COM の旧単キー (S 表示のキー文字用)。
static char com_key_for(const sh_file_t *f) {
    if (f->drive != SH_DRIVE_B) {
        return 0;
    }
    const char *nm = flash_catalog[f->slot - TAPE_PSRAM_SLOTS].name;
    if (nm == NULL) {
        return 0;
    }
    if (strcmp(nm, "EHBASIC.COM") == 0) return 'E';
    if (strcmp(nm, "MSBASIC.COM") == 0) return 'M';
    if (strcmp(nm, "BASIC.COM") == 0) return 'R';
    if (strcmp(nm, "RVM.COM") == 0) return 'V';
    return 0;
}

// COM 起動 (静的 img_launch を current_image にする)。
// true = 起動する (shell_loop が true を返す)。
static bool launch_com_file(const sh_file_t *f, uint32_t off,
                            uint32_t plen, const char *tail_arg) {
    if (plen > MEMORY_SIZE) {
        printf("Program too big to fit in memory\n");
        return false;
    }
    char dn[SH_NAME_MAX + 1];
    sh_display_name(f, dn);
    strncpy(img_launch_name, f->name[0] ? f->name : dn, SH_NAME_MAX);
    img_launch_name[SH_NAME_MAX] = '\0';
    // COM 形式 (ヘッダ剥がし) はペイロード sum、生起動は全体 sum。
    uint16_t sum = (off == COM_HEADER_LEN)
                       ? com_bsd_sum(f->data + off, plen)
                       : f->sum;
    const char *rev = NULL;
    if (f->drive == SH_DRIVE_B) {
        rev = flash_catalog[f->slot - TAPE_PSRAM_SLOTS].rev;
        if (rev != NULL && rev[0] == '\0') {
            rev = NULL;
        }
    }
    img_launch = (image_t){ f->data + off, (size_t)plen,
                            img_launch_name, com_key_for(f),
                            (long)sum, rev };
    current_image = &img_launch;
    set_tail(tail_arg, false);
    return true;
}

// UNT 起動 (slot7 へ写して RVM を AUTO 実行する)。
static bool launch_unt_file(const sh_file_t *f, const char *tail_arg) {
    memmove((void *)(TAPE_PSRAM + 7u * TAPE_SIZE), f->data,
            (size_t)f->len);
    tape_rp[7] = 0;
    tape_wp[7] = f->len;
    slot_sum[7] = f->sum;
    // 名前は他 A: スロットと重複しない場合のみ登録する。
    bool reg = false;
    if (f->name[0]) {
        reg = true;
        for (uint32_t i = 0; i < TAPE_PSRAM_SLOTS; i++) {
            if (i != 7u && tape_name[i][0] &&
                strcmp(tape_name[i], f->name) == 0) {
                reg = false;
                break;
            }
        }
    }
    a_set_name(7, reg ? f->name : "");
    current_image = &img_v;
    set_tail(tail_arg, true);
    // AUTO 起動: 帰還時に /V なら STAT 行を出す (Step3)。
    pipe_state = SH_PIPE_RUN;
    pipe_build = false;
    pipe_verbose = shell_verbose;
    return true;
}

static void print_bas_guidance(const sh_file_t *f) {
    printf("Use COMPILE %c:%s, or LOAD it with R\n",
           drive_char(f->drive), f->name);
}

// 分類済み起動 (COM/UNT/BAS)。true = 起動する。
static bool launch_classified(int idx, int kind, uint32_t off,
                              uint32_t plen, const char *tail_arg) {
    const sh_file_t *f = &shell_snap[idx];
    if (kind == SH_LAUNCH_COM) {
        return launch_com_file(f, off, plen, tail_arg);
    }
    if (kind == SH_LAUNCH_UNT) {
        return launch_unt_file(f, tail_arg);
    }
    if (kind == SH_LAUNCH_BAS) {
        print_bas_guidance(f);
        return false;
    }
    printf("Bad command or file name\n");
    return false;
}

// 裸ファイル名起動 (token は大文字化済み動詞トークン)。
// true = 起動する。
static bool bare_launch(const char *token, const char *tail_arg) {
    int n = build_snapshot();
    int idx = -1, kind = SH_LAUNCH_NONE, vcode = 0;
    uint32_t off = 0, plen = 0;
    int rc = sh_bare_search(shell_snap, n, token, shell_path,
                            verify_on, &idx, &kind, &off, &plen,
                            &vcode);
    if (rc == SH_OK) {
        if (idx < 0 || idx >= n) {
            printf("Bad command or file name\n");
            return false;
        }
        return launch_classified(idx, kind, off, plen, tail_arg);
    }
    if (rc == SH_ERR_BAS) {
        if (idx >= 0 && idx < n) {
            print_bas_guidance(&shell_snap[idx]);
        } else {
            printf("Bad command or file name\n");
        }
        return false;
    }
    if (rc == SH_ERR_INVALID) {
        printf("Invalid file name\n");
        return false;
    }
    // VERIFY 失敗・BADCMD・不在はすべて Bad command (DOS 形)。
    printf("Bad command or file name\n");
    return false;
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
    // CRLF 送信では LOAD 行の CR で確定した余り LF が空行として
    // 届くため、ヘッダ前の空行は読み飛ばす。
    do {
        cmd_read_line("> ", line, sizeof line);
    } while (line[0] == '\0');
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
        if (!sh_normalize_name(end, hdr_name)) {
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
    sh_uud_t u;
    sh_uud_init(&u);
    u.expected = (uint32_t)count;
    while (!u.done) {
        int ch = cmd_getchar();
        sh_uud_feed(&u, (char)ch, load_sink, &ctx);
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

// カタログ表示 (S 用ベンチ顔: 現行書式・全スロット)。
// 通常 DIR は sh_format_dir の DOS 書式を verb_dir が直接駆動する。
static void print_catalog(void) {
    int n = build_snapshot();
    sh_format_dir(shell_snap, n, -1, NULL, false, false, true,
                  b_is_modified(), emit_plain_line, NULL);
}

static void cmd_status(void) {
    printf("IMAGE: ");
    print_image_id(current_image);
    printf(" (%c)\n", current_image->key ? current_image->key : '-');
    printf("CURRENT DRIVE: %c:  CURRENT SLOT: %d\n",
           drive_char(cur_drive), cur_slot);
    // 非既定設定がある場合のみ SETTINGS 1行を出す。
    {
        char setbuf[128] = "";
        char pb[16];
        bool any = false;
        if (!verify_on) {
            strcat(setbuf, any ? ", VERIFY OFF" : "VERIFY OFF");
            any = true;
        }
        if (!(shell_path[0] == SH_DRIVE_A && shell_path[1] == SH_DRIVE_B)) {
            path_string(pb, sizeof pb);
            strcat(setbuf, any ? ", PATH=" : "PATH=");
            strcat(setbuf, pb);
            any = true;
        }
        if (bench_face) {
            strcat(setbuf, any ? ", PROMPT SLOT" : "PROMPT SLOT");
            any = true;
        }
        bool b_unlocked = false;
        for (uint32_t i = 0; i < FLASH_CATALOG_COUNT; i++) {
            if (!b_ro[i]) {
                b_unlocked = true;
            }
        }
        if (b_unlocked) {
            strcat(setbuf, any ? ", B ATTRIB -R" : "B ATTRIB -R");
            any = true;
        }
        if (b_is_modified()) {
            strcat(setbuf, any ? ", B MODIFIED" : "B MODIFIED");
            any = true;
        }
        if (any) {
            printf("SETTINGS: %s\n", setbuf);
        }
    }
    print_catalog();
    printf("MC68K_CLK: %lu Hz, SYS: %lu Hz\n",
           (unsigned long)MC68K_CLK,
           (unsigned long)clock_get_hz(clk_sys));
}

static void print_help(void) {
    printf("DIR [spec] [/P] [/W]  list files (current drive unless spec)\n");
    printf("TYPE file [/P]        show file\n");
    printf("COPY src [dst]        copy file\n");
    printf("MOVE src dst          move/rename file\n");
    printf("DEL file [/Y]         delete file (KILL alias)\n");
    printf("REN old new           rename file\n");
    printf("NAME spec             name a slot (name / n:name)\n");
    printf("LOAD [spec]           receive into slot ($0 = image)\n");
    printf("PUNCH file            send file (header + uuencode)\n");
    printf("DUMP file [/s[,len]]  hex dump\n");
    printf("CLS                   clear screen\n");
    printf("VER                   firmware and image versions\n");
    printf("CHKDSK                verify file sums\n");
    printf("PATH [A:;B:]          show/set search path\n");
    printf("DRIVE                 drive status\n");
    printf("VERIFY [ON|OFF]       COM/UNT magic check\n");
    printf("ATTRIB [+R|-R] file   B: file attributes\n");
    printf("PROMPT [SLOT|DOS]     prompt style\n");
    printf("RUN file [tail] [/V]  run COM/UNT file\n");
    printf("COMPILE src [dst] [/V]  compile BAS to UNT\n");
    printf("BUILD src [tail] [/V]   compile and run\n");
    printf("BASIC [tail]          run BASIC.COM\n");
    printf("E M R V               run EhBASIC / MS-BASIC / BASIC / RVM\n");
    printf("G                     re-run current image\n");
    printf("S                     status    Q  park    HELP  this list\n");
    printf("A: / B:               switch drive    n  select slot\n");
}


// --- 動詞本体 (返り値 true = 起動する) ---

// SLOTn 擬似名のスロット番号 (該当なしは -1)。
static int slotn_number(const char *name) {
    int v = 0;
    if (strncmp(name, "SLOT", 4) != 0 || name[4] == '\0') {
        return -1;
    }
    for (int i = 4; name[i]; i++) {
        if (name[i] < '0' || name[i] > '9') {
            return -1;
        }
        v = v * 10 + (name[i] - '0');
        if (v > 255) {
            return -1;
        }
    }
    return v;
}

// 無名スロット1件分の DIR 節 (sh_format_dir の exact は実名一致
// のため SLOTn 擬似名はこちらで出す。書式は通常節と同形)。
static void emit_single_dir(const sh_file_t *f, page_ctx_t *pc) {
    char line[128];
    char dn[SH_NAME_MAX + 1];
    int d = f->drive;
    snprintf(line, sizeof line, " Volume in drive %c is %s",
             drive_char(d), d == SH_DRIVE_A ? "PSRAM" : "FLASH");
    emit_paged_line(line, pc);
    snprintf(line, sizeof line, " Directory of %c:\\", drive_char(d));
    emit_paged_line(line, pc);
    emit_paged_line("", pc);
    sh_display_name(f, dn);
    snprintf(line, sizeof line, "%-17s%7lu %04X", dn,
             (unsigned long)f->len, (unsigned)f->sum);
    emit_paged_line(line, pc);
    if (d == SH_DRIVE_A) {
        int free_slots = 0;
        for (uint32_t i = 0; i < TAPE_PSRAM_SLOTS; i++) {
            if (sh_is_empty_slot(&shell_snap[i])) {
                free_slots++;
            }
        }
        snprintf(line, sizeof line,
                 "        %d file(s)      %d slot(s) free", 1,
                 free_slots);
    } else {
        snprintf(line, sizeof line, "        %d file(s)%s", 1,
                 b_is_modified() ? " (modified)" : "");
    }
    emit_paged_line(line, pc);
}

static bool verb_dir(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile > 1) {
        printf("Bad command or file name\n");
        return false;
    }
    int n = build_snapshot();
    page_ctx_t pc = { va.sw_p, 0, false };
    if (va.nfile == 1 && sh_has_wildcard(va.file[0])) {
        // Step7: パターン絞り込み (フッタ件数は一致件数、
        // 空きスロット数は全体のまま。一致なしは File not found)。
        sh_pat_t pt;
        if (!parse_pattern_or_report(va.file[0], &pt)) {
            return false;
        }
        int df = pt.drive >= 0 ? pt.drive : cur_drive;
        int rc = sh_format_dir(shell_snap, n, df, pt.pattern, true,
                               va.sw_w, bench_face, b_is_modified(),
                               emit_paged_line, &pc);
        if (rc == 0) {
            printf("File not found\n");
        }
        return false;
    }
    if (bench_face) {
        int bfilter = -1;
        if (va.nfile == 1) {
            sh_spec_t sp;
            if (!parse_spec_or_report(va.file[0], &sp)) {
                return false;
            }
            if (sp.drive_only) {
                bfilter = sp.drive;
            } else {
                int idx;
                if (!resolve_read_or_report(va.file[0], &idx)) {
                    return false;
                }
                char line[128];
                const sh_file_t *f = &shell_snap[idx];
                snprintf(line, sizeof line, "%2lu %-17s%7lu %s",
                         (unsigned long)f->slot,
                         f->name[0] ? f->name : "-",
                         (unsigned long)f->len,
                         f->attrib_r ? "R-" : "RW");
                if (f->len > 0) {
                    char tail[16];
                    snprintf(tail, sizeof tail, " %04X", (unsigned)f->sum);
                    strncat(line, tail, sizeof line - strlen(line) - 1);
                }
                emit_paged_line(line, &pc);
                return false;
            }
        }
        int rc = sh_format_dir(shell_snap, n, bfilter, NULL, false,
                               va.sw_w, true,
                               b_is_modified(), emit_paged_line, &pc);
        if (rc < 0) {
            print_sh_err(rc);
        }
        return false;
    }
    int drive_filter = cur_drive;
    char exact[SH_NAME_MAX + 1] = "";
    const char *exact_p = NULL;
    if (va.nfile == 1) {
        sh_spec_t sp;
        if (!parse_spec_or_report(va.file[0], &sp)) {
            return false;
        }
        if (sp.drive_only) {
            drive_filter = sp.drive;
        } else if (sp.slot >= 0) {
            drive_filter = drive_of_slot(sp.slot);
            if (sp.name[0]) {
                strcpy(exact, sp.name);
                exact_p = exact;
            } else {
                if (sh_is_empty_slot(&shell_snap[sp.slot])) {
                    printf("File not found\n");
                    return false;
                }
                sh_display_name(&shell_snap[sp.slot], exact);
                exact_p = exact;
            }
        } else if (sp.name[0]) {
            drive_filter = sp.drive >= 0 ? sp.drive : cur_drive;
            strcpy(exact, sp.name);
            exact_p = exact;
        } else {
            printf("Invalid file name\n");
            return false;
        }
    }
    int rc = sh_format_dir(shell_snap, n, drive_filter, exact_p, false,
                           va.sw_w, false, b_is_modified(),
                           emit_paged_line, &pc);
    if (exact_p != NULL && rc == 0) {
        // exact は実名一致のみ。SLOTn 擬似名 (無名スロット) は
        // こちらで拾い、それでも無ければ File not found。
        int sn = slotn_number(exact_p);
        if (sn >= 0 && sn < n &&
            (int)shell_snap[sn].drive == drive_filter &&
            shell_snap[sn].name[0] == '\0' &&
            shell_snap[sn].len > 0) {
            emit_single_dir(&shell_snap[sn], &pc);
        } else {
            printf("File not found\n");
        }
    }
    return false;
}

static bool verb_type(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_w || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile != 1) {
        printf("Bad command or file name\n");
        return false;
    }
    int idx;
    if (!resolve_read_or_report(va.file[0], &idx)) {
        return false;
    }
    const sh_file_t *f = &shell_snap[idx];
    int lines = 0;
    bool ctrlc = false;
    for (uint32_t i = 0; i < f->len; i++) {
        if (va.sw_p && lines >= 23) {
            stdio_flush();
            if (!more_prompt()) {
                break;
            }
            lines = 0;
        }
        putchar_raw(f->data[i]);
        if (f->data[i] == '\n') {
            lines++;
        }
        if ((i & 255u) == 255u) {
            stdio_flush();
            if (poll_ctrl_c()) {
                ctrlc = true;
                break;
            }
        }
    }
    stdio_flush();
    if (ctrlc) {
        shell_newline();
        stdio_flush();
    }
    return false;
}

// 1件コピー本体。sidx はスロット番号 (= スナップショット行)。
// 失敗文言はここで出す。成功時は true (件数表示は呼び出し側)。
static bool do_copy(int sidx, sh_spec_t *dsp) {
    int n = build_snapshot();
    char src_name[SH_NAME_MAX + 1];
    sh_display_name(&shell_snap[sidx], src_name);
    int didx;
    char name_out[SH_NAME_MAX + 1] = "";
    int rc = sh_resolve_write(shell_snap, n, dsp, cur_drive, &didx,
                              name_out);
    if (rc != SH_OK) {
        print_sh_err(rc);
        return false;
    }
    if (didx == sidx) {
        printf("File cannot be copied onto itself\n");
        return false;
    }
    if (didx >= (int)TAPE_PSRAM_SLOTS) {
        printf("Access denied\n");
        return false;
    }
    if (dsp->slot >= 0 && dsp->name[0] == '\0') {
        // 数値スロット宛は「置き場」指定: 元ファイルの名前を採用
        // する (MOVE のスロット宛と統一)。
        if (sh_name_taken(shell_snap, n, SH_DRIVE_A, src_name, didx)) {
            printf("Duplicate file name or file not found\n");
            return false;
        }
        strcpy(name_out, src_name);
    }
    a_copy_data(didx, &shell_snap[sidx]);
    a_set_name(didx, name_out);
    return true;
}

static bool verb_copy(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_p || va.sw_w || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile < 1 || va.nfile > 2) {
        printf("Bad command or file name\n");
        return false;
    }
    if (va.nfile == 2 && sh_has_wildcard(va.file[1])) {
        // 宛先パターンは対象外 (改名は REN の語幹写像で)。
        printf("Invalid file name\n");
        return false;
    }
    if (sh_has_wildcard(va.file[0])) {
        // Step7: 複数ソース → ドライブ宛の反復形。
        sh_pat_t pt;
        if (!parse_pattern_or_report(va.file[0], &pt)) {
            return false;
        }
        int slots[TAPE_VALID_SLOTS];
        int cnt = collect_pattern_slots(&pt, slots);
        if (cnt == 0) {
            printf("File not found\n");
            return false;
        }
        int dst_drive;
        bool drive_dest;
        sh_spec_t dsp;
        memset(&dsp, 0, sizeof dsp);
        dsp.drive = -1;
        dsp.slot = -1;
        if (va.nfile == 1) {
            dst_drive = cur_drive;
            drive_dest = true;
        } else {
            if (!parse_spec_or_report(va.file[1], &dsp)) {
                return false;
            }
            if (dsp.drive_only) {
                dst_drive = dsp.drive;
                drive_dest = true;
            } else if (dsp.empty) {
                printf("Bad command or file name\n");
                return false;
            } else {
                dst_drive = -1;
                drive_dest = false;
            }
        }
        if (!drive_dest) {
            // ファイル名宛は単一ソース時のみ。
            if (cnt > 1) {
                printf("Invalid parameter\n");
                return false;
            }
            if (do_copy(slots[0], &dsp)) {
                printf("1 file(s) copied\n");
            }
            return false;
        }
        if (dst_drive == SH_DRIVE_B) {
            printf("Access denied\n");
            return false;
        }
        int copied = 0;
        for (int k = 0; k < cnt; k++) {
            build_snapshot();
            char src_name[SH_NAME_MAX + 1];
            sh_display_name(&shell_snap[slots[k]], src_name);
            sh_spec_t d2;
            memset(&d2, 0, sizeof d2);
            d2.drive = SH_DRIVE_A;
            d2.slot = -1;
            strcpy(d2.name, src_name);
            if (do_copy(slots[k], &d2)) {
                copied++;
            }
        }
        printf("%d file(s) copied\n", copied);
        return false;
    }
    int sidx;
    if (!resolve_read_or_report(va.file[0], &sidx)) {
        return false;
    }
    int n = build_snapshot();
    (void)n;
    char src_name[SH_NAME_MAX + 1];
    sh_display_name(&shell_snap[sidx], src_name);
    sh_spec_t dsp;
    memset(&dsp, 0, sizeof dsp);
    dsp.drive = -1;
    dsp.slot = -1;
    if (va.nfile == 1) {
        dsp.drive = cur_drive;
        strcpy(dsp.name, src_name);
    } else {
        if (!parse_spec_or_report(va.file[1], &dsp)) {
            return false;
        }
        if (dsp.drive_only) {
            int dd = dsp.drive;
            memset(&dsp, 0, sizeof dsp);
            dsp.drive = dd;
            dsp.slot = -1;
            strcpy(dsp.name, src_name);
        } else if (dsp.empty) {
            printf("Bad command or file name\n");
            return false;
        }
    }
    if (do_copy(sidx, &dsp)) {
        printf("1 file(s) copied\n");
    }
    return false;
}

// 1件 MOVE 本体 (文言・成功表示込み)。sidx はスロット番号。
static void move_one(int sidx, sh_spec_t *dspp) {
    sh_spec_t dsp = *dspp;
    int n = build_snapshot();
    int src_drive = shell_snap[sidx].drive;
    int dst_drive = dsp.drive >= 0 ? dsp.drive
                    : (dsp.slot >= 0 ? drive_of_slot(dsp.slot)
                                     : cur_drive);
    if (src_drive != dst_drive) {
        printf("Access denied\n");  // A->B / B->A はともに拒否
        return;
    }
    if (src_drive == SH_DRIVE_B) {
        if (b_ro[sidx - (int)TAPE_PSRAM_SLOTS]) {
            printf("Access denied\n");
            return;
        }
        if (!dsp.name[0] || (dsp.slot >= 0 && dsp.slot != sidx)) {
            printf("Invalid file name\n");
            return;
        }
        if (strcmp(dsp.name, shell_snap[sidx].name) == 0 ||
            sh_name_taken(shell_snap, n, SH_DRIVE_B, dsp.name, sidx)) {
            printf("Duplicate file name or file not found\n");
            return;
        }
        b_set_name(sidx - (int)TAPE_PSRAM_SLOTS, dsp.name);
        printf("1 file(s) moved\n");
        return;
    }
    // A: -> A: (改名相当)
    if (dsp.drive_only) {
        printf("Duplicate file name or file not found\n");
        return;
    }
    if (dsp.slot >= 0) {
        int didx = dsp.slot;
        if (didx == sidx) {
            if (!dsp.name[0] ||
                (shell_snap[sidx].name[0] &&
                 strcmp(dsp.name, shell_snap[sidx].name) == 0) ||
                sh_name_taken(shell_snap, n, SH_DRIVE_A, dsp.name,
                              sidx)) {
                printf("Duplicate file name or file not found\n");
                return;
            }
            a_set_name(sidx, dsp.name);
            printf("1 file(s) moved\n");
            return;
        }
        if (!sh_is_empty_slot(&shell_snap[didx])) {
            printf("Duplicate file name or file not found\n");
            return;
        }
        const char *newname = dsp.name[0] ? dsp.name
                                          : shell_snap[sidx].name;
        if (newname[0] &&
            sh_name_taken(shell_snap, n, SH_DRIVE_A, newname, sidx)) {
            printf("Duplicate file name or file not found\n");
            return;
        }
        a_copy_data(didx, &shell_snap[sidx]);
        a_set_name(didx, newname);
        a_clear_slot(sidx);
        printf("1 file(s) moved\n");
        return;
    }
    if (!dsp.name[0]) {
        printf("Invalid file name\n");
        return;
    }
    if ((shell_snap[sidx].name[0] &&
         strcmp(dsp.name, shell_snap[sidx].name) == 0) ||
        sh_name_taken(shell_snap, n, SH_DRIVE_A, dsp.name, sidx)) {
        printf("Duplicate file name or file not found\n");
        return;
    }
    a_set_name(sidx, dsp.name);
    printf("1 file(s) moved\n");
    return;
}

static bool verb_move(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_p || va.sw_w || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile != 2) {
        printf("Bad command or file name\n");
        return false;
    }
    if (sh_has_wildcard(va.file[1])) {
        // 宛先パターンは対象外 (改名は REN の語幹写像で)。
        printf("Invalid file name\n");
        return false;
    }
    if (sh_has_wildcard(va.file[0])) {
        // Step7: COPY と同じ反復形 (宛先はドライブ形が必須)。
        // ドライブ間 MOVE は設計 §2 で禁止のため、同ドライブ
        // 宛は単一形の文言 (A: Duplicate / B: Invalid file
        // name) を1回出して終わる。
        sh_pat_t pt;
        if (!parse_pattern_or_report(va.file[0], &pt)) {
            return false;
        }
        int slots[TAPE_VALID_SLOTS];
        int cnt = collect_pattern_slots(&pt, slots);
        if (cnt == 0) {
            printf("File not found\n");
            return false;
        }
        sh_spec_t dsp;
        if (!parse_spec_or_report(va.file[1], &dsp)) {
            return false;
        }
        if (!dsp.drive_only) {
            if (cnt > 1) {
                printf("Invalid parameter\n");
                return false;
            }
            move_one(slots[0], &dsp);
            return false;
        }
        int src_drive = pt.drive >= 0 ? pt.drive : cur_drive;
        if (src_drive != dsp.drive) {
            printf("Access denied\n");
            return false;
        }
        if (src_drive == SH_DRIVE_B) {
            printf("Invalid file name\n");
        } else {
            printf("Duplicate file name or file not found\n");
        }
        return false;
    }
    int sidx;
    if (!resolve_read_or_report(va.file[0], &sidx)) {
        return false;
    }
    sh_spec_t dsp;
    if (!parse_spec_or_report(va.file[1], &dsp)) {
        return false;
    }
    move_one(sidx, &dsp);
    return false;
}

static bool verb_del(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_p || va.sw_w || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile != 1) {
        printf("Bad command or file name\n");
        return false;
    }
    if (sh_has_wildcard(va.file[0])) {
        // Step7: 一致全件が対象。確認は現行形 (ファイルごと、
        // /Y で抑止)。B: は各件非表示化 (ro は Access denied)。
        sh_pat_t pt;
        if (!parse_pattern_or_report(va.file[0], &pt)) {
            return false;
        }
        int slots[TAPE_VALID_SLOTS];
        int cnt = collect_pattern_slots(&pt, slots);
        if (cnt == 0) {
            printf("File not found\n");
            return false;
        }
        int deleted = 0;
        for (int k = 0; k < cnt; k++) {
            int slot = slots[k];
            build_snapshot();
            const sh_file_t *f = &shell_snap[slot];
            if (f->hidden || sh_is_empty_slot(f)) {
                continue;
            }
            if (slot >= (int)TAPE_PSRAM_SLOTS &&
                b_ro[slot - (int)TAPE_PSRAM_SLOTS]) {
                printf("Access denied\n");
                continue;
            }
            if (!va.sw_y) {
                char dn[SH_NAME_MAX + 1];
                sh_display_name(f, dn);
                if (!confirm_delete(dn)) {
                    continue;
                }
            }
            if (slot < (int)TAPE_PSRAM_SLOTS) {
                a_clear_slot(slot);
            } else {
                b_hidden[slot - (int)TAPE_PSRAM_SLOTS] = true;
            }
            deleted++;
        }
        if (deleted > 0) {
            printf("%d file(s) deleted\n", deleted);
        }
        return false;
    }
    int idx;
    if (!resolve_read_or_report(va.file[0], &idx)) {
        return false;
    }
    if (idx >= (int)TAPE_PSRAM_SLOTS &&
        b_ro[idx - (int)TAPE_PSRAM_SLOTS]) {
        printf("Access denied\n");
        return false;
    }
    if (!va.sw_y) {
        char dn[SH_NAME_MAX + 1];
        sh_display_name(&shell_snap[idx], dn);
        if (!confirm_delete(dn)) {
            return false;
        }
    }
    if (idx < (int)TAPE_PSRAM_SLOTS) {
        a_clear_slot(idx);
    } else {
        b_hidden[idx - (int)TAPE_PSRAM_SLOTS] = true;
    }
    printf("1 file(s) deleted\n");
    return false;
}

static bool verb_ren(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_p || va.sw_w || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile != 2) {
        printf("Bad command or file name\n");
        return false;
    }
    if (sh_has_wildcard(va.file[0]) || sh_has_wildcard(va.file[1])) {
        // Step7: 語幹写像 (sh_ren_map_name) の反復形。
        // 件ごとに写像→重複検査→改名。失敗は件ごとに文言を
        // 出して続行し、成功件数を末尾に出す。
        sh_pat_t opt, npt;
        if (!parse_pattern_or_report(va.file[1], &npt)) {
            return false;
        }
        int slots[TAPE_VALID_SLOTS];
        int cnt;
        int src_drive;
        if (sh_has_wildcard(va.file[0])) {
            if (!parse_pattern_or_report(va.file[0], &opt)) {
                return false;
            }
            src_drive = opt.drive >= 0 ? opt.drive : cur_drive;
            cnt = collect_pattern_slots(&opt, slots);
        } else {
            // 旧側が単一形 (数値スロット等) で新側だけ
            // パターンの場合: 単一解決した1件に写像する。
            int sidx;
            if (!resolve_read_or_report(va.file[0], &sidx)) {
                return false;
            }
            slots[0] = sidx;
            cnt = 1;
            src_drive = shell_snap[sidx].drive;
        }
        if (npt.drive >= 0 && npt.drive != src_drive) {
            printf("Invalid file name\n");
            return false;
        }
        if (cnt == 0) {
            printf("File not found\n");
            return false;
        }
        int renamed = 0;
        for (int k = 0; k < cnt; k++) {
            int slot = slots[k];
            int n = build_snapshot();
            const sh_file_t *f = &shell_snap[slot];
            if (f->hidden || sh_is_empty_slot(f)) {
                continue;
            }
            char disp[SH_NAME_MAX + 1];
            sh_display_name(f, disp);
            char newname[SH_NAME_MAX + 1];
            if (!sh_ren_map_name(disp, npt.pattern, newname)) {
                printf("Invalid file name\n");
                continue;
            }
            if (f->drive == SH_DRIVE_B) {
                if (b_ro[slot - (int)TAPE_PSRAM_SLOTS]) {
                    printf("Access denied\n");
                    continue;
                }
                if (strcmp(newname, f->name) == 0 ||
                    sh_name_taken(shell_snap, n, SH_DRIVE_B, newname,
                                  slot)) {
                    printf("Duplicate file name or file not found\n");
                    continue;
                }
                b_set_name(slot - (int)TAPE_PSRAM_SLOTS, newname);
            } else {
                if ((f->name[0] &&
                     strcmp(newname, f->name) == 0) ||
                    sh_name_taken(shell_snap, n, SH_DRIVE_A, newname,
                                  slot)) {
                    printf("Duplicate file name or file not found\n");
                    continue;
                }
                a_set_name(slot, newname);
            }
            renamed++;
        }
        if (renamed > 0) {
            printf("%d file(s) renamed\n", renamed);
        }
        return false;
    }
    int sidx;
    if (!resolve_read_or_report(va.file[0], &sidx)) {
        return false;
    }
    int n = build_snapshot();
    sh_spec_t nsp;
    if (!parse_spec_or_report(va.file[1], &nsp)) {
        return false;
    }
    if (!nsp.name[0] ||
        (nsp.drive >= 0 && nsp.drive != shell_snap[sidx].drive) ||
        (nsp.slot >= 0 && nsp.slot != sidx)) {
        printf("Invalid file name\n");
        return false;
    }
    if (shell_snap[sidx].drive == SH_DRIVE_B) {
        if (b_ro[sidx - (int)TAPE_PSRAM_SLOTS]) {
            printf("Access denied\n");
            return false;
        }
        if (strcmp(nsp.name, shell_snap[sidx].name) == 0 ||
            sh_name_taken(shell_snap, n, SH_DRIVE_B, nsp.name, sidx)) {
            printf("Duplicate file name or file not found\n");
            return false;
        }
        b_set_name(sidx - (int)TAPE_PSRAM_SLOTS, nsp.name);
    } else {
        if ((shell_snap[sidx].name[0] &&
             strcmp(nsp.name, shell_snap[sidx].name) == 0) ||
            sh_name_taken(shell_snap, n, SH_DRIVE_A, nsp.name, sidx)) {
            printf("Duplicate file name or file not found\n");
            return false;
        }
        a_set_name(sidx, nsp.name);
    }
    printf("1 file(s) renamed\n");
    return false;
}

static bool verb_name(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_p || va.sw_w || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile != 1) {
        printf("Bad command or file name\n");
        return false;
    }
    sh_spec_t sp;
    if (!parse_spec_or_report(va.file[0], &sp)) {
        return false;
    }
    if (!sp.name[0]) {
        printf("Invalid file name\n");
        return false;
    }
    int target;
    if (sp.slot >= 0) {
        target = sp.slot;
    } else {
        if (sp.drive >= 0 && sp.drive != drive_of_slot(cur_slot)) {
            printf("Invalid file name\n");
            return false;
        }
        target = cur_slot;
    }
    int n = build_snapshot();
    if (target >= (int)TAPE_PSRAM_SLOTS) {
        if (b_ro[target - (int)TAPE_PSRAM_SLOTS]) {
            printf("Access denied\n");
            return false;
        }
        if (sh_name_taken(shell_snap, n, SH_DRIVE_B, sp.name, target)) {
            printf("Duplicate file name or file not found\n");
            return false;
        }
        b_set_name(target - (int)TAPE_PSRAM_SLOTS, sp.name);
    } else {
        if (sh_name_taken(shell_snap, n, SH_DRIVE_A, sp.name, target)) {
            printf("Duplicate file name or file not found\n");
            return false;
        }
        a_set_name(target, sp.name);  // 空スロット命名も可
    }
    printf("1 file(s) renamed\n");
    return false;
}

static bool verb_load(const char *arg) {
    if (strcmp(arg, "$0") == 0) {
        cmd_load(-1, "");
        return false;
    }
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_p || va.sw_w || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile > 1) {
        printf("Bad command or file name\n");
        return false;
    }
    if (va.nfile == 0) {
        if (cur_slot >= (int)TAPE_PSRAM_SLOTS) {
            printf("Access denied\n");
            return false;
        }
        cmd_load(cur_slot, "");
        return false;
    }
    sh_spec_t sp;
    if (!parse_spec_or_report(va.file[0], &sp)) {
        return false;
    }
    int n = build_snapshot();
    if (sp.drive_only) {
        printf("Invalid file name\n");
        return false;
    }
    if (sp.slot >= 0) {
        if (sp.slot >= (int)TAPE_PSRAM_SLOTS) {
            printf("Access denied\n");
            return false;
        }
        if (sp.name[0] &&
            sh_name_taken(shell_snap, n, SH_DRIVE_A, sp.name, sp.slot)) {
            printf("Duplicate file name or file not found\n");
            return false;  // 受信前に中断
        }
        cmd_load(sp.slot, sp.name);
        return false;
    }
    int didx;
    char name_out[SH_NAME_MAX + 1] = "";
    int rc = sh_resolve_write(shell_snap, n, &sp, cur_drive, &didx,
                              name_out);
    if (rc != SH_OK) {
        print_sh_err(rc);
        return false;
    }
    cmd_load(didx, name_out);
    return false;
}

static bool verb_punch(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_p || va.sw_w || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile != 1) {
        printf("Bad command or file name\n");
        return false;
    }
    int idx;
    if (!resolve_read_or_report(va.file[0], &idx)) {
        return false;
    }
    const sh_file_t *f = &shell_snap[idx];
    printf("%lu %04X", (unsigned long)f->len, (unsigned)f->sum);
    if (f->name[0]) {
        printf(" %s", f->name);
    }
    printf("\n");
    sh_uu_encode(f->data, f->len, f->name, emit_plain_line, NULL);
    stdio_flush();
    return false;
}

static bool verb_dump(const char *arg) {
    char work[80];
    char *tok[4];
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    int ntok = split_tokens(work, tok, 4);
    if (ntok < 1 || ntok > 2) {
        printf("Bad command or file name\n");
        return false;
    }
    int idx;
    if (!resolve_read_or_report(tok[0], &idx)) {
        return false;
    }
    uint32_t start = 0, dlen = 0;
    bool has_len = false;
    if (ntok == 2) {
        const char *r = tok[1];
        char *end = NULL;
        if (r[0] != '/') {
            printf("Bad command or file name\n");
            return false;
        }
        unsigned long s = strtoul(r + 1, &end, 0);
        if (end == r + 1) {
            printf("Bad command or file name\n");
            return false;
        }
        start = (uint32_t)s;
        if (*end == ',') {
            const char *lp = end + 1;
            unsigned long l = strtoul(lp, &end, 0);
            if (end == lp) {
                printf("Bad command or file name\n");
                return false;
            }
            dlen = (uint32_t)l;
            has_len = true;
        }
        if (*end != '\0') {
            printf("Bad command or file name\n");
            return false;
        }
    }
    const sh_file_t *f = &shell_snap[idx];
    if (start > f->len) {
        start = f->len;
    }
    uint32_t avail = f->len - start;
    uint32_t todo = has_len ? (dlen < avail ? dlen : avail) : avail;
    char buf[160];
    for (uint32_t off = start; off < start + todo; off += 16u) {
        sh_format_dump_line(f->data, f->len, off, buf, sizeof buf);
        printf("%s\n", buf);
        if (poll_ctrl_c()) {
            break;
        }
    }
    stdio_flush();
    return false;
}

static bool verb_chkdsk(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_p || va.sw_w || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile != 0) {
        printf("Bad command or file name\n");
        return false;
    }
    int n = build_snapshot();
    int checked = 0, errors = 0;
    for (int i = 0; i < n; i++) {
        const sh_file_t *f = &shell_snap[i];
        if (f->drive == SH_DRIVE_A && sh_is_empty_slot(f)) {
            continue;
        }
        checked++;
        bool ok = com_bsd_sum(f->data, f->len) == f->sum;
        if (ok && f->type == FC_TYPE_COM) {
            uint32_t plen = 0;
            ok = com_verify(f->data, f->len, &plen) == 0;
        }
        if (ok && f->type == FC_TYPE_UNT) {
            ok = sh_unt_verify(f->data, f->len) == 0;
        }
        char dn[SH_NAME_MAX + 1];
        sh_display_name(f, dn);
        printf("%c:%s %lu %04X %s\n", drive_char(f->drive), dn,
               (unsigned long)f->len, (unsigned)f->sum,
               ok ? "OK" : "NG");
        if (!ok) {
            errors++;
        }
    }
    printf("CHKDSK: %d file(s) checked, %d error(s)\n", checked, errors);
    return false;
}

static bool verb_path(const char *arg) {
    char work[80];
    char *tok[4];
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    int ntok = split_tokens(work, tok, 4);
    if (ntok == 0) {
        char pb[16];
        path_string(pb, sizeof pb);
        printf("PATH=%s\n", pb);
        return false;
    }
    if (ntok == 1 && tok_eq_ci(tok[0], "A:;B:")) {
        shell_path[0] = SH_DRIVE_A;
        shell_path[1] = SH_DRIVE_B;
    } else if (ntok == 1 && tok_eq_ci(tok[0], "B:;A:")) {
        shell_path[0] = SH_DRIVE_B;
        shell_path[1] = SH_DRIVE_A;
    } else if (ntok == 1 && tok_eq_ci(tok[0], "A:")) {
        shell_path[0] = SH_DRIVE_A;
        shell_path[1] = -1;
    } else if (ntok == 1 && tok_eq_ci(tok[0], "B:")) {
        shell_path[0] = SH_DRIVE_B;
        shell_path[1] = -1;
    } else {
        printf("Invalid drive specification\n");
    }
    return false;
}

static bool verb_drive(const char *arg) {
    char work[80];
    verb_args_t va;
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    parse_verb_args(work, &va);
    if (va.bad_switch || va.sw_p || va.sw_w || va.sw_y || va.sw_v) {
        printf("Invalid switch\n");
        return false;
    }
    if (va.nfile != 0) {
        printf("Bad command or file name\n");
        return false;
    }
    int n = build_snapshot();
    int afiles = 0, afree = 0, bfiles = 0;
    for (int i = 0; i < n; i++) {
        if (shell_snap[i].drive == SH_DRIVE_A) {
            if (sh_is_empty_slot(&shell_snap[i])) {
                afree++;
            } else {
                afiles++;
            }
        } else if (!shell_snap[i].hidden) {
            bfiles++;
        }
    }
    printf("A: PSRAM %d file(s), %d slot(s) free\n", afiles, afree);
    printf("B: FLASH %d file(s) (read-only)%s\n", bfiles,
           b_is_modified() ? " (modified)" : "");
    return false;
}

static bool verb_verify(const char *arg) {
    char work[80];
    char *tok[4];
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    int ntok = split_tokens(work, tok, 4);
    if (ntok == 0) {
        printf("VERIFY is %s\n", verify_on ? "ON" : "OFF");
    } else if (ntok == 1 && tok_eq_ci(tok[0], "ON")) {
        verify_on = true;
    } else if (ntok == 1 && tok_eq_ci(tok[0], "OFF")) {
        verify_on = false;
    } else {
        printf("Bad command or file name\n");
    }
    return false;
}

static bool verb_attrib(const char *arg) {
    char work[80];
    char *tok[4];
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    int ntok = split_tokens(work, tok, 4);
    int mode = 0;  // 0=表示, +1=+R, -1=-R
    const char *file = NULL;
    if (ntok == 1) {
        file = tok[0];
    } else if (ntok == 2) {
        const char *s = tok[0];
        char c = s[1];
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        if ((s[0] != '+' && s[0] != '-') || c != 'R' || s[2] != '\0') {
            printf("Bad command or file name\n");
            return false;
        }
        mode = s[0] == '+' ? 1 : -1;
        file = tok[1];
    } else {
        printf("Bad command or file name\n");
        return false;
    }
    int idx;
    if (!resolve_read_or_report(file, &idx)) {
        return false;
    }
    if (mode == 0) {
        char dn[SH_NAME_MAX + 1];
        sh_display_name(&shell_snap[idx], dn);
        printf("%c %c:%s\n", shell_snap[idx].attrib_r ? 'R' : ' ',
               drive_char(shell_snap[idx].drive), dn);
        return false;
    }
    if (idx < (int)TAPE_PSRAM_SLOTS) {
        printf("Access denied\n");
        return false;
    }
    b_ro[idx - (int)TAPE_PSRAM_SLOTS] = mode > 0;
    return false;
}

static bool verb_prompt(const char *arg) {
    char work[80];
    char *tok[4];
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    int ntok = split_tokens(work, tok, 4);
    if (ntok == 0) {
        printf("PROMPT=%s\n", bench_face ? "SLOT" : "DOS");
    } else if (ntok == 1 && tok_eq_ci(tok[0], "SLOT")) {
        bench_face = true;
    } else if (ntok == 1 && tok_eq_ci(tok[0], "DOS")) {
        bench_face = false;
    } else {
        printf("Bad command or file name\n");
    }
    return false;
}

static bool verb_run(const char *arg) {
    char work[80];
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    char *p = work;
    while (*p == ' ') {
        p++;
    }
    char *tok = p;
    while (*p && *p != ' ') {
        p++;
    }
    char *tail;
    if (*p) {
        *p++ = '\0';
        while (*p == ' ') {
            p++;
        }
        tail = p;
    } else {
        tail = p;
    }
    if (!*tok) {
        printf("Bad command or file name\n");
        return false;
    }
    int idx;
    // 拡張子なしは裸名探索順 (.COM -> .UNT -> .BAS) で補う
    // (R2.8 hw8: RUN TEST が TEST.UNT 存在下で File not
    // found になった実機指摘)。検証失敗は下の分類で
    // Bad command になる (裸名起動と統一)。
    if (!resolve_read_quiet(tok, &idx) &&
        !resolve_read_with_ext(tok, ".COM", &idx) &&
        !resolve_read_with_ext(tok, ".UNT", &idx) &&
        !resolve_read_with_ext(tok, ".BAS", &idx)) {
        if (!resolve_read_or_report(tok, &idx)) {
            return false;
        }
    }
    int kind = SH_LAUNCH_NONE, vcode = 0;
    uint32_t off = 0, plen = 0;
    int rc = sh_classify_launch(&shell_snap[idx], verify_on, &kind,
                                &off, &plen, &vcode);
    if (rc == SH_ERR_BAS || (rc == SH_OK && kind == SH_LAUNCH_BAS)) {
        print_bas_guidance(&shell_snap[idx]);
        return false;
    }
    if (rc != SH_OK) {
        printf("Bad command or file name\n");
        return false;
    }
    return launch_classified(idx, kind, off, plen, tail);
}

// テール生文字列に /V トークンが含まれるか (BUILD の COMPILE 段
// 表示判定用。テール自体は RUN 段で set_tail が解釈する)。
static bool tail_has_verbose(const char *arg) {
    char work[80];
    char *tok[8];
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    int ntok = split_tokens(work, tok, 8);
    for (int i = 0; i < ntok && i < 8; i++) {
        if (tok_is_switch(tok[i], 'V')) {
            return true;
        }
    }
    return false;
}

// AUTO 起動の帰還処理 (shell_loop 入口で1回だけ呼ばれる)。
// true = BUILD の RUN 段を起動する (shell_loop が true を返す)。
// STAT 0 は無言、STAT 1/2 の詳細表示は VM 側 (Step4) に任せ、
// /V 時のみ "STAT <n>" を出す。COMPILE の成否は検証が正
// (成功条件は STAT==0 かつトレーラ検証合格。STAT 1/2 では
// slot7 に BCOMP.UNT コピーが残り検証に合格し得るため)。
static bool pipe_on_return(void) {
    int stat = shell_stat;
    if (sh_pipe_show_stat(pipe_verbose)) {
        printf("STAT %d\n", stat);
    }
    if (pipe_state == SH_PIPE_RUN) {
        pipe_state = SH_PIPE_IDLE;
        return false;
    }
    // SH_PIPE_COMPILE: slot7 の出力を検証する (常時、VERIFY
    // OFF でも省略しない)。
    const uint8_t *ud =
        (const uint8_t *)(TAPE_PSRAM + 7u * TAPE_SIZE);
    uint32_t ulen = tape_wp[7];
    bool vok = sh_unt_verify(ud, ulen) == 0;
    sh_pipe_action_t act =
        sh_pipe_on_return(pipe_state, stat, vok, pipe_build);
    if (act == SH_PIPE_ACT_DONE_FAIL) {
        printf("COMPILE FAILED\n");
        a_set_name(7, "");  // スクラッチの名前は落とす
        pipe_state = SH_PIPE_IDLE;
        return false;
    }
    // 成功: 宛先へ写し、サイズと sum を表示する。
    uint16_t usum = com_bsd_sum(ud, ulen);
    if (pipe_didx != 7) {
        memmove((void *)(TAPE_PSRAM + (size_t)pipe_didx * TAPE_SIZE),
                ud, (size_t)ulen);
        tape_rp[pipe_didx] = 0;
        tape_wp[pipe_didx] = ulen;
        slot_sum[pipe_didx] = usum;
        a_set_name(7, "");  // スクラッチの名前は落とす
    }
    a_set_name(pipe_didx, pipe_dst_name);
    char dn[SH_NAME_MAX + 1];
    if (pipe_dst_name[0]) {
        strncpy(dn, pipe_dst_name, SH_NAME_MAX);
        dn[SH_NAME_MAX] = '\0';
    } else {
        snprintf(dn, sizeof dn, "SLOT%d", pipe_didx);
    }
    printf("%s %lu %04X\n", dn, (unsigned long)ulen,
           (unsigned)usum);
    if (act == SH_PIPE_ACT_LAUNCH_RUN) {
        // BUILD: slot7 のユニットをそのまま AUTO 実行する。
        pipe_state = SH_PIPE_RUN;
        pipe_build = false;
        current_image = &img_v;
        set_tail(pipe_tail_raw, true);
        pipe_verbose = shell_verbose;
        return true;
    }
    pipe_state = SH_PIPE_IDLE;
    return false;
}

// COMPILE / BUILD。src を slot6 へ、B:BCOMP.UNT を slot7 へ
// 写し (slot6/7 スクラッチ正式化: 保存・復元なし)、RVM を
// AUTO 起動する。帰還後の検証・宛先コピーは pipe_on_return。
static bool verb_compile_build(const char *arg, bool build) {
    char work[80];
    strncpy(work, arg, sizeof work - 1);
    work[sizeof work - 1] = '\0';
    const char *src_tok = NULL;
    const char *dst_tok = NULL;
    const char *tail_raw = "";
    bool verbose = false;
    if (build) {
        // BUILD src [tail...] [/V]: 第1トークンが src、残りは
        // RUN 段のテール (dst は既定名のみ)。
        char *p = work;
        while (*p == ' ') {
            p++;
        }
        src_tok = p;
        while (*p && *p != ' ') {
            p++;
        }
        if (*p) {
            *p++ = '\0';
            while (*p == ' ') {
                p++;
            }
            tail_raw = p;
        }
        if (!*src_tok) {
            printf("Bad command or file name\n");
            return false;
        }
        verbose = tail_has_verbose(tail_raw);
    } else {
        verb_args_t va;
        parse_verb_args(work, &va);
        if (va.bad_switch || va.sw_p || va.sw_w || va.sw_y) {
            printf("Invalid switch\n");
            return false;
        }
        if (va.nfile < 1 || va.nfile > 2) {
            printf("Bad command or file name\n");
            return false;
        }
        src_tok = va.file[0];
        dst_tok = va.nfile == 2 ? va.file[1] : NULL;
        verbose = va.sw_v;
    }
    int sidx;
    // 拡張子なしの src は .BAS を補う (R2.8 hw8: BUILD HELLO
    // が File not found になった実機指摘)。明示拡張子はそのまま。
    if (!resolve_read_quiet(src_tok, &sidx) &&
        !resolve_read_with_ext(src_tok, ".BAS", &sidx)) {
        if (!resolve_read_or_report(src_tok, &sidx)) {
            return false;
        }
    }
    sh_file_t srcf = shell_snap[sidx];  // 以後の snapshot 再構築に備える
    int n = build_snapshot();
    // 宛先解決 (コピー前に確定する。slot6/7 上書きの影響を受けない)。
    sh_spec_t dsp;
    memset(&dsp, 0, sizeof dsp);
    dsp.drive = -1;
    dsp.slot = -1;
    char dname[SH_NAME_MAX + 1];
    if (dst_tok != NULL) {
        if (!parse_spec_or_report(dst_tok, &dsp)) {
            return false;
        }
        if (dsp.drive_only) {
            int dd = dsp.drive;
            char sd[SH_NAME_MAX + 1];
            sh_display_name(&srcf, sd);
            if (!sh_compile_dst_name(sd, dname)) {
                printf("Invalid file name\n");
                return false;
            }
            memset(&dsp, 0, sizeof dsp);
            dsp.drive = dd;
            dsp.slot = -1;
            strcpy(dsp.name, dname);
        } else if (dsp.empty) {
            printf("Bad command or file name\n");
            return false;
        }
    } else {
        char sd[SH_NAME_MAX + 1];
        sh_display_name(&srcf, sd);
        if (!sh_compile_dst_name(sd, dname)) {
            printf("Invalid file name\n");
            return false;
        }
        dsp.drive = SH_DRIVE_A;
        strcpy(dsp.name, dname);
    }
    int didx;
    char name_out[SH_NAME_MAX + 1] = "";
    int rc = sh_resolve_write(shell_snap, n, &dsp, cur_drive,
                              &didx, name_out);
    if (rc != SH_OK) {
        print_sh_err(rc);
        return false;
    }
    const flash_cat_entry_t *bc = cat_find("BCOMP.UNT");
    if (bc == NULL || bc->data == NULL) {
        printf("File not found\n");
        return false;
    }
    // src→slot6 (src が slot7 でも先に写すので安全)。
    a_copy_data(6, &srcf);
    if (srcf.name[0] &&
        !sh_name_taken(shell_snap, n, SH_DRIVE_A, srcf.name, 6)) {
        a_set_name(6, srcf.name);
    } else {
        a_set_name(6, "");
    }
    // BCOMP.UNT→slot7。
    memmove((void *)(TAPE_PSRAM + 7u * TAPE_SIZE), bc->data,
            (size_t)bc->len);
    tape_rp[7] = 0;
    tape_wp[7] = bc->len;
    slot_sum[7] = bc->sum;
    a_set_name(7, "BCOMP.UNT");
    // パイプライン状態を設定して AUTO 起動する (テールは空。
    // BUILD のテールは RUN 段で設定する)。
    pipe_state = SH_PIPE_COMPILE;
    pipe_build = build;
    pipe_verbose = verbose;
    pipe_didx = didx;
    strncpy(pipe_dst_name, name_out, SH_NAME_MAX);
    pipe_dst_name[SH_NAME_MAX] = '\0';
    strncpy(pipe_tail_raw, tail_raw, sizeof pipe_tail_raw - 1);
    pipe_tail_raw[sizeof pipe_tail_raw - 1] = '\0';
    current_image = &img_v;
    set_tail("", true);
    shell_verbose = verbose;
    return true;
}

// true = current_image を実行する。false = Q (従来パークへ)。
// プロンプトは "A> "/"B> " (ベンチ顔では "<slot>> ")。旧単キーは
// 1 文字コマンドとして存続する (E/M/R/V/G/S/Q、L は LOAD の別名)。
// 動詞不一致時は裸ファイル名起動へ落ちる。
static bool shell_loop(void) {
    char line[80];
    // AUTO 起動の帰還処理 (BUILD の RUN 段起動時はそのまま true)。
    if (pipe_state != SH_PIPE_IDLE && pipe_on_return()) {
        return true;
    }
    for (;;) {
        char prompt[16];
        build_prompt(prompt, sizeof prompt);
        printf("%s", prompt);
        stdio_flush();
        cmd_read_line(prompt, line, sizeof line);
        // 動詞と引数に割る (引数は先頭/末尾空白を除去済み)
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
        // ドライブ切替 "A:" / "B:"
        if (strcmp(verb, "A:") == 0 || strcmp(verb, "B:") == 0) {
            if (*arg) {
                printf("Bad command or file name\n");
                continue;
            }
            cur_drive = verb[0] == 'B' ? SH_DRIVE_B : SH_DRIVE_A;
            if (drive_of_slot(cur_slot) != cur_drive) {
                cur_slot = cur_drive == SH_DRIVE_B
                               ? (int)TAPE_PSRAM_SLOTS
                               : 0;
            }
            continue;
        }
        if (strlen(verb) == 2 && verb[1] == ':' &&
            verb[0] >= 'A' && verb[0] <= 'Z') {
            printf("Invalid drive specification\n");
            continue;
        }
        // 裸の "n" / "n:" (引数なし): スロット選択 (ドライブ追随)
        if (!*arg) {
            char vbuf[80];
            strncpy(vbuf, verb, sizeof vbuf - 1);
            vbuf[sizeof vbuf - 1] = '\0';
            size_t vl = strlen(vbuf);
            if (vl > 1 && vbuf[vl - 1] == ':') {
                vbuf[vl - 1] = '\0';
            }
            sh_spec_t sp;
            if (sh_parse_filespec(vbuf, (int)TAPE_PSRAM_SLOTS,
                                  (int)FLASH_CATALOG_COUNT, &sp) == SH_OK &&
                sp.slot >= 0 && !sp.name[0] && !sp.drive_only &&
                !sp.empty) {
                cur_slot = sp.slot;
                cur_drive = drive_of_slot(cur_slot);
                continue;
            }
            bool alldig = vbuf[0] != '\0';
            for (size_t i = 0; vbuf[i]; i++) {
                if (vbuf[i] < '0' || vbuf[i] > '9') {
                    alldig = false;
                }
            }
            if (alldig) {
                printf("Invalid file name\n");
                continue;
            }
        }
        if (strcmp(verb, "DIR") == 0) {
            verb_dir(arg);
        } else if (strcmp(verb, "TYPE") == 0) {
            verb_type(arg);
        } else if (strcmp(verb, "COPY") == 0) {
            verb_copy(arg);
        } else if (strcmp(verb, "MOVE") == 0) {
            verb_move(arg);
        } else if (strcmp(verb, "DEL") == 0 ||
                   strcmp(verb, "KILL") == 0) {
            verb_del(arg);
        } else if (strcmp(verb, "REN") == 0) {
            verb_ren(arg);
        } else if (strcmp(verb, "NAME") == 0) {
            verb_name(arg);
        } else if (strcmp(verb, "LOAD") == 0 || strcmp(verb, "L") == 0) {
            verb_load(arg);
        } else if (strcmp(verb, "PUNCH") == 0) {
            verb_punch(arg);
        } else if (strcmp(verb, "DUMP") == 0) {
            verb_dump(arg);
        } else if (strcmp(verb, "CLS") == 0) {
            printf("\x1b[2J\x1b[H");
        } else if (strcmp(verb, "VER") == 0) {
            printf("FW: %s\n", FW_REV);
            print_image_list();
        } else if (strcmp(verb, "CHKDSK") == 0) {
            verb_chkdsk(arg);
        } else if (strcmp(verb, "PATH") == 0) {
            verb_path(arg);
        } else if (strcmp(verb, "DRIVE") == 0) {
            verb_drive(arg);
        } else if (strcmp(verb, "VERIFY") == 0) {
            verb_verify(arg);
        } else if (strcmp(verb, "ATTRIB") == 0) {
            verb_attrib(arg);
        } else if (strcmp(verb, "PROMPT") == 0) {
            verb_prompt(arg);
        } else if (strcmp(verb, "RUN") == 0) {
            if (verb_run(arg)) {
                return true;
            }
        } else if (strcmp(verb, "BASIC") == 0) {
            if (bare_launch("BASIC", arg)) {
                return true;
            }
        } else if (strcmp(verb, "COMPILE") == 0) {
            if (verb_compile_build(arg, false)) {
                return true;
            }
        } else if (strcmp(verb, "BUILD") == 0) {
            if (verb_compile_build(arg, true)) {
                return true;
            }
        } else if (strcmp(verb, "S") == 0) {
            cmd_status();
        } else if (strcmp(verb, "HELP") == 0) {
            print_help();
        } else if (strcmp(verb, "E") == 0) {
            current_image = &img_e;
            set_tail(arg, false);
            return true;
        } else if (strcmp(verb, "M") == 0) {
            current_image = &img_m;
            set_tail(arg, false);
            return true;
        } else if (strcmp(verb, "R") == 0) {
            current_image = &img_r;
            set_tail(arg, false);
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
            set_tail(arg, false);
            return true;
        } else if (strcmp(verb, "G") == 0) {
            if (*arg) {
                set_tail_ex(arg, false, true);  // AUTO は維持
            } else {
                shell_stat = 2;
            }
            return true;
        } else if (strcmp(verb, "Q") == 0) {
            return false;
        } else {
            if (bare_launch(verb, arg)) {
                return true;
            }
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
