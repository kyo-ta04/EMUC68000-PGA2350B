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
//   GPIO 44     DTACK#   out, アイドル H / サービス完了後 L (ハンドシェイク)
//   GPIO 45     RESET#   out, 起動時 L
//   GPIO 46     CLK      PWM, 50%

#include <stdio.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/pwm.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/qmi.h"  // bench E1: QMI M1_TIMING rescale (from current FW)
#include "hardware/vreg.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "tusb.h" // TinyUSB
#include "ehbasic.h"  // EhBASIC program image
#include "msbasic.h"  // MS-BASIC 68K R2.13 rd-c image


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
#define A23_MASK (1u << (38u - 32u))  // A23 = GPIO38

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
#define MC68K_CLK   5000000u  // デフォルト (無入力時)
// #define MC68K_CLK_CUSTOM 5357142u  // キー0: 端数はここを書き換える (例 300MHz/56=5.357MHz)
#define MC68K_CLK_CUSTOM 10000000u  // キー0: 端数はここを書き換える (例 300MHz/56=5.357MHz)
#define CLK_BOOT_HZ 100000u

#define RP2350_CLK 300000000u

// ACIA 経路の人工 wait (us)。0=なし。1000 で DTACK ウェイト吸収の判別実験。
// #define ACIA_WAIT_US 1000
#define ACIA_WAIT_US 0

// 0 番地に載せるイメージ。1=test1, 2=test2, 3=test3, 4=test4, 5=EhBASIC, 6=MS-BASIC R2.13 rd-c
#ifndef TEST_SELECT
#define TEST_SELECT 6
#endif



// 68000 memory emulation area (64KB) aligned to 64KB boundary for performance
static uint8_t __attribute__((aligned(65536))) __not_in_flash("bus_memory")  memory[MEMORY_SIZE];

static uint32_t dump_high[DUMP_MAX];
static uint32_t dump_low[DUMP_MAX];
static int di;

// SSP=0, PC=0。0x0008 で JMP $0008 を繰り返す
static const uint8_t test1[] = {
    0x00, 0x00, 0x00, 0x00,  // SP 0x0000
    0x00, 0x00, 0x00, 0x00,  // PC 0x0008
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
    0x48, 0x40,                                     // 0x0012: MOVEM.L D0, -(SP)
    0x10, 0x39, 0x00, 0x80, 0xE0, 0x01,             // 0x0014: MOVE.B $80E001, D0 (ステータスレジスタ)
    0xC0, 0x3C, 0x00, 0x02,                         // 0x001A: ANDI.B #$02, D0  (TDREチェック)
    0x67, 0xF4,                                     // 0x0020: BEQ.S WAIT_TX    (-12バイト = 0x0014)
    0x48, 0x40,                                     // 0x0022: MOVEM.L (SP)+, D0
    0x13, 0xC0, 0x00, 0x80, 0xE0, 0x00,             // 0x0024: MOVE.B D0, $80E000 (データ送信)
    0x4E, 0x75,                                     // 0x002A: RTS
    
    // 0x002C: 文字列出力サブルーチン (PUTS)
    0x10, 0x18,                                     // 0x002C: MOVE.B (A0)+, D0
    0x67, 0x00, 0x00, 0x06,                         // 0x002E: BEQ.W PUTS_END   (PC+$0006 = 0x0036)
    0x61, 0xE0,                                     // 0x0032: BSR.S PUTCHAR    (-32バイト = 0x0012)
    0x60, 0xF6,                                     // 0x0034: BRA.S PUTS       (-10バイト = 0x002C)
    0x4E, 0x75,                                     // 0x0036: RTS
    
    // 0x0038: 文字列データ領域 (MSG)
    0x0D, 0x0A,                                     // 0x0038: CR, LF
    0x48, 0x65, 0x6C, 0x6C, 0x6F, 0x20, 0x4D, 0x43, // 0x003A: "Hello MC"
    0x36, 0x38, 0x30, 0x30, 0x38, 0x20, 0x57, 0x6F, // 0x0042: "68008 Wo"
    0x72, 0x6C, 0x64, 0x21,                         // 0x004A: "rld!"
    0x0D, 0x0A, 0x0D, 0x0A,                         // 0x004E: CR, LF, CR, LF
    0x00                                            // 0x0052: ヌル終端文字
};

// ACIA ループバック。$80E001 bit0(RDRF) を待って $80E000 を読み、
// bit1(TDRE) を待って同じバイトを $80E000 へ書く。
static const uint8_t test4[] = {
    0x00, 0x00, 0xA0, 0x00,              // 0x0000: 初期SSP 0x0000A000
    0x00, 0x00, 0x00, 0x08,              // 0x0004: 初期PC  0x00000008
    0x10, 0x39, 0x00, 0x80, 0xE0, 0x01,  // 0x0008: MOVE.B $80E001, D0
    0x02, 0x00, 0x00, 0x01,              // 0x000E: ANDI.B #1, D0
    0x67, 0xF4,                          // 0x0012: BEQ.S  $800008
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
    case 5:
        *len = ehbasic_size;
        *name = "EhBASIC";
        return EhBASIC;
    case 6:
        *len = msbasic_rd_c_size;
        *name = "MS-BASIC 68K R2.13 rd-c (30122B/sum32370)";
        return msbasic_rd_c;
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

//  USB CDC へ出す。
static void acia_output_usb(uint8_t ch) {
    if (!stdio_usb_connected()) {
        return;
    }
    putchar_raw((int)ch);
    stdio_flush();
}

// Python の data_bus_set_output と同じ順序。
// uds/lds はマスク値そのもの (0 ならそのレーンがアサート)。
__force_inline inline void data_bus_set_output(uint32_t uds, uint32_t lds, uint32_t data) {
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

__force_inline static void data_bus_set_input(void) {
    sio_hw->gpio_oe_clr = DATA_MASK;
}

// GPIO16-31 が A1-A16、GPIO32-38 が A17-A23。
__force_inline static uint32_t bus_address(uint32_t high, uint32_t low) {
    return (((high & 0x7Fu) << 17) | (low >> 15)) & 0x00FFFFFEu;
}

__force_inline static uint32_t read_hi_gpio(void) {
    return(sio_hw->gpio_hi_in);
}

__force_inline static uint32_t read_low_gpio(void) {
    return(sio_hw->gpio_in);
}

// GPIO0-31 と GPIO32-47 を読む。__force_inline なので呼び出しには残らず、
// その場の2本のロードになる。
__force_inline static void read_all_gpio(uint32_t *low, uint32_t *high) {
    *low = sio_hw->gpio_in;
    *high = sio_hw->gpio_hi_in;
}

// DTACK direct SIO control (for speed in bus_emu)
// GPIO44 は上位バンク。原子 SET/CLR エイリアスへ単独ストアする。
// 旧ヘルパーは gpio_out (GPIO0-31) を RMW しており DTACK を
// 動かさない潜在バグだったため差し替え (2026-12-26 プラン §0)。
__force_inline static void dtack_low(void)  { sio_hw->gpio_hi_clr = DTACK_MASK; }  // assert (active low)
__force_inline static void dtack_high(void) { sio_hw->gpio_hi_set = DTACK_MASK; }  // deassert (high)


// 通信専用のコア0,1で共有するUART通信のためのグローバル変数
static volatile uint8_t __attribute__((section(".scratch_x"))) uart_tx_data; // 送信データバッファ(Z80からPicoへ: 1バイト)
static volatile uint8_t __attribute__((section(".scratch_x"))) uart_rx_data; // 受信データバッファ(PicoからZ80へ: 1バイト)
static volatile bool __attribute__((section(".scratch_x"))) uart_tx_ready; // 送信可フラグ (true=Ready, false=Busy)
static volatile bool __attribute__((section(".scratch_x"))) uart_rx_ready; // 受信完了フラグ (true=Ready, false=Empty)
static volatile bool __attribute__((section(".scratch_x"))) exit_flag = false;
static volatile bool reset_off_requested = false;
static uint32_t mc68k_clk_hz = MC68K_CLK;

// 起動時クロック選択。キー1-9 = 1-9MHz、キー0 = MC68K_CLK_CUSTOM。
// 3 秒以内にキー入力が無ければデフォルト 5MHz。
// sys 300MHz を割り切れない周波数は PWM top 切り捨てで実周波数がずれる
// (例 7MHz -> top42 -> 実 7.143MHz)。表示は実周波数。
static void select_clock(void) {
    printf("MC68K clock: [1]1 [2]2 [3]3 [4]4 [5]5(default) [6]6 [7]7 [8]8 [9]9 MHz, [0]custom %.3fMHz\n",
           MC68K_CLK_CUSTOM / 1000000.0);
    printf("press key within 3s..\n");
    absolute_time_t deadline = make_timeout_time_ms(3000);
    while (!time_reached(deadline)) {
        int ch = getchar_timeout_us(100000);
        if (ch < 0) continue;
        if (ch >= '1' && ch <= '9') {
            mc68k_clk_hz = (uint32_t)(ch - '0') * 1000000u;
            break;
        }
        if (ch == '0') {
            mc68k_clk_hz = MC68K_CLK_CUSTOM;
            break;
        }
        if (ch == '\r' || ch == '\n') break;
    }
    uint32_t top = clock_get_hz(clk_sys) / mc68k_clk_hz;
    printf("selected %.3fMHz (actual %.3fMHz, /%lu)\n",
           mc68k_clk_hz / 1000000.0,
           clock_get_hz(clk_sys) / (double)top / 1000000.0,
           (unsigned long)top);
}


void __attribute__((optimize("O3"))) __time_critical_func(bus_emu(void)) {
    uart_tx_data = 0;
    uart_rx_data = 0;
    uart_tx_ready = true;
    uart_rx_ready = false;
    exit_flag = false;

//    // アイドル H で開始。DS 両 H へ同期してから最初のサイクルを受ける。
    dtack_low();
//    dtack_high();
//    data_bus_set_input();
//    while ((read_hi_gpio() & DS_MASK) != DS_MASK) { }

    while (!exit_flag) {
        // --- DS 立下り待ち (UDS/LDS どちらか L) ---
        uint32_t high;
        do {
            high = read_hi_gpio();
        } while ((high & DS_MASK) == DS_MASK);
        uint32_t low = read_low_gpio();

        // --- ワード経路の直線化 (2026-12-28 プラン) ---
        // 命令フェッチは常に両DS L / R/W H のワードリード。
        // A23=1 (ACIA $80E000 含む) は下の汎用経路へ落とす。
        uint32_t ctrl = high & (DS_MASK | RW_MASK | A23_MASK);
        if (__builtin_expect(ctrl == RW_MASK, 1)) {        // ワードリード
            uint32_t ad = bus_address(high, low) & MEMADRS_MASK;
            dtack_low();
            uint32_t data = __builtin_bswap16(*(uint16_t *)(memory + ad));
            sio_hw->gpio_set = data;
            sio_hw->gpio_clr = (~data) & DATA_MASK;
            sio_hw->gpio_oe_set = DATA_MASK;
            while ((read_hi_gpio() & DS_MASK) != DS_MASK) { }
            sio_hw->gpio_oe_clr = DATA_MASK;
            dtack_high();
            continue;
        }
        if (__builtin_expect(ctrl == 0, 0)) {              // ワードライト
            uint32_t ad = bus_address(high, low) & MEMADRS_MASK;
            dtack_low();
            *(uint16_t *)(memory + ad) = __builtin_bswap16((uint16_t)low);
            while ((read_hi_gpio() & DS_MASK) != DS_MASK) { }
            dtack_high();
            continue;
        }

        uint32_t rw  = high & RW_MASK;
        uint32_t uds = high & UDS_MASK;
        uint32_t lds = high & LDS_MASK;
        uint32_t adrs = bus_address(high, low);
        uint32_t data;

        // --- アドレス先行デコード: メモリ直行、ACIA は後段 ---
        if (__builtin_expect(adrs != ACIA_BASE, 1)) {              // メモリ (熱経路)
            dtack_low();
            uint32_t ad = adrs & MEMADRS_MASK;
            if (rw) {                          // READ
                data = 0;
                if (uds == 0) {
                    data = ((uint32_t)memory[ad] << 8);
                }
                if (lds == 0) {
                    data = (data & 0xFF00u) | memory[ad + 1u];
                }
                data_bus_set_output(uds, lds, data);
                while ((read_hi_gpio() & DS_MASK) != DS_MASK) { } // 解放:DS両H待ち → バス解放 (最短経路)
                data_bus_set_input();
                dtack_high();
            } else {                           // WRITE
                data = low & DATA_MASK;
                if (uds == 0) {
                    memory[ad] = (uint8_t)(data >> 8);
                }
                if (lds == 0) {
                    memory[ad + 1u] = (uint8_t)(data & 0xFFu);
                }
                while ((read_hi_gpio() & DS_MASK) != DS_MASK) { } // DS両H待ち
                dtack_high();
            }
        } else {                               // ACIA $80E000
            if (rw) {                          // READ
                if (lds == 0) {                // ACIAC status
                    uint8_t r = uart_rx_ready ? 0x01 : 0x00;
                    r |= uart_tx_ready ? 0x02 : 0x00;
                    data = (data & 0xFF00u) | r;
                }
                if (uds == 0) {                // ACIAD RX data
                    uint32_t r = uart_rx_ready ? ((uint32_t)uart_rx_data << 8) : 0;
                    uart_rx_ready = false;     // consume
                    data = (data & 0x00FFu) | r;
                }
                data_bus_set_output(uds, lds, data);
#if ACIA_WAIT_US
                sleep_us(ACIA_WAIT_US);
#endif
                dtack_low();
                while ((read_hi_gpio() & DS_MASK) != DS_MASK) { } // 解放:DS両H待ち → バス解放
                data_bus_set_input();
            } else {                           // WRITE
                data = low & DATA_MASK;
                if (uds == 0 && uart_tx_ready) {
                    uart_tx_data = (uint8_t)(data >> 8);
                    uart_tx_ready = false;
                }
#if ACIA_WAIT_US
                sleep_us(ACIA_WAIT_US);
#endif
                dtack_low();
                while ((read_hi_gpio() & DS_MASK) != DS_MASK) { } // DS両H待ち
            }
            dtack_high();
        }
    }

    dtack_high();
    data_bus_set_input();
}

static void reset_off(void);


//
// --- UART Task (Core 0) ---
//
void uart_task(void) {
    printf("task UART start - Core0\n\n");
    while (true) {
        if (reset_off_requested) {
            reset_off_requested = false;
            reset_off();
        }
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
        sleep_us(500); // 500us待機（CPU負荷を下げるため）
    }
    exit_flag = true;
}


static void reset_off(void) {
    printf("RESET-OFF\n");
    printf("MC68K_CLK = %.3fkHz..\n", mc68k_clk_hz / 1000.0);
    clk_set_hz(mc68k_clk_hz);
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


int main(void) {
    vreg_set_voltage(VREG_VOLTAGE_1_30);
    sleep_ms(10);
    uint32_t qmi_m1_before = 0, qmi_m1_after = 0;
//    set_sys_clock_khz(300000, true);
    set_sys_clock_khz(RP2350_CLK / 1000, true);
    // bench E1 transplant from current FW: hardware_psram auto-init
    // computed QMI M1_TIMING at the 150 MHz boot clock. Doubling
    // clk_sys means doubling each sys-clock-denominated field to
    // keep the proven waveform: CLKDIV 2->4 (SCK stays 75 MHz),
    // RXDELAY 2->4, MIN_DESELECT 2->4, MAX_SELECT 18->36.
    // Expected: M1_TIMING 0x60242202 -> 0x60484404.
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
        volatile uint8_t dummy = *(volatile uint8_t *)0x15000000u;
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
    pin_output_high(PIN_DTACK);  // DTACK アイドル H (ハンドシェイク)
    pin_output_low(PIN_RESET);
    clk_start();

    absolute_time_t usb_deadline = make_timeout_time_ms(2000);
    while (!stdio_usb_connected() && !time_reached(usb_deadline)) {
        sleep_ms(10);
    }

    printf("EMUC68000-PGA2350B Rev0.0 bench-psram E1.7 dtack-hs word-fast + MS-BASIC R2.13 (base b0b65a0)\n");
    printf("RP2350 CLK: %dMHz\n", RP2350_CLK / 1000000);
    printf("QMI M1_TIMING: %08X -> %08X (300 MHz rescale)\n", (unsigned)qmi_m1_before, (unsigned)qmi_m1_after);
    printf("ACIAD: %06X, ACIAC: %06X\n", ACIAD, ACIAC);
    printf("MEMORY: %d Byte\n", MEMORY_SIZE);
    select_clock();
    printf("Start..\n");
    size_t test_len = 0;
    const char *test_name = "test3";
    const uint8_t *test_image = selected_test(&test_len, &test_name);
    printf("Load %s\n", test_name);
    load_to_memory(test_image, test_len, 0x0000);

    printf("RESET-ON\n");
    sleep_ms(1);
    printf("ROMエミュレータ起動 - Core1\n");
    multicore_launch_core1(bus_emu);
    sleep_ms(1);
    if (add_alarm_in_ms(2000, reset_off_alarm_callback, NULL, false) < 0) {
        panic("Failed to schedule RESET-OFF alarm");
    }
    uart_task();

    printf("RESET-ON\n");
    gpio_put(PIN_RESET, 0);
    sleep_ms(500);
    printf("CLK-OFF\n");
    clk_stop();

    if (true) {
        dump_trace();
    }
    printf("END\n");
    while (true) {
        tight_loop_contents();
        sleep_ms(1000);
    }
}
