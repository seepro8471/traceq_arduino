// 하드웨어에 닿는 함수의 가짜 정의 — 선언은 전부 실제 헤더(코어·RTClib·LCD·EEPROM).
#include "harness.h"
#include <HardwareSerial.h>
#include "HardwareSerial_private.h"
#include <avr/eeprom.h>
#include <LiquidCrystal_I2C.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "TraceQ_Arduino/data/PinMap.hpp"

// ── 결과 로그 ──
char g_log[4096];
uint16_t g_pass, g_fail;
static uint16_t s_logLen;
// 로그가 차면 run.sh 의 gdb 가 log_flush 에서 멈춰 지금까지를 찍고, 버퍼는 처음부터 다시 쓴다(18차). 종전엔 4096B 를 넘는 시험
// (t_gg2m·t_notify·t_a9)의 뒤쪽 실측 줄이 통째로 안 보였다. 한 줄이 kLogLine 을 넘어 잘리면 g_satLog 로 센다.
// ★중단점 함수 둘(log_flush · sim_done_stop)은 몸이 달라야 한다 — 같으면 LTO 가 한 주소로 접어(-fipa-icf) gdb 가 한쪽 명령만 돌린다
//  (요약이 안 찍히고 전량 TIMEOUT 이 났다 · 18차). 서로 다른 값을 쓰게 해 둔다.
volatile uint8_t g_stopMark;
extern "C" __attribute__((noinline)) void log_flush() { g_stopMark = 1; asm volatile(""); }
// 포화(17차 경고의 구멍 메움 · 18차): 가득 찬 LCD·시리얼 로그에 "없다" 가 나온 질문과 가득 찬 부저 로그의 횟수 질문은 믿을 수 없다
// → g_satAsk 로 세어 done() 이 빨강으로 만든다(경고 줄은 실행당 한 번뿐이었고 runall 에 안 보였고 g_log 가 차면 사라졌다).
// 표지는 logs_clear/buzz_clear 가 내린다(구간마다 다시 판정). 문구는 .data 를 먹으므로 짧게 — t_a4 가 RAM 관문 40B 안팎 앞이다.
uint8_t g_satAsk, g_satLog;
// 조용히 잘린 시험 입력(버튼 스크립트·시리얼 주입·조각 수·dwell 칸)과 버튼 대기에 끊긴 loop — 0 이 아니면 done() 이 빨강(19차).
uint8_t g_simCut, g_loopCut;
static void sim_cut() { if (g_simCut < 255) ++g_simCut; }
static bool s_fullLcd, s_fullSerial, s_fullBuzz;
static const int kLogLine = 640;
void tlog(const char *fmt, ...)
{
    if ((int)sizeof(g_log) - (int)s_logLen - 1 < kLogLine) { log_flush(); s_logLen = 0; g_log[0] = 0; }
    va_list ap;
    va_start(ap, fmt);
    const int room = (int)sizeof(g_log) - (int)s_logLen - 1;
    const int n = vsnprintf(g_log + s_logLen, room, fmt, ap);
    if (n >= room) { s_logLen += room - 1; if (g_satLog < 255) ++g_satLog; }
    else if (n > 0) s_logLen += n;
    va_end(ap);
}
// 실패 줄만 모으는 작은 버퍼 — g_log 가 넘쳐도 무엇이 실패했는지는 반드시 남는다.
char g_failLog[1024];
static uint16_t s_failLen;
void flog(const char *name)
{
    const int room = (int)sizeof(g_failLog) - (int)s_failLen - 1;
    if (room <= 1) return;
    const int n = snprintf(g_failLog + s_failLen, room, "FAIL %s\n", name);
    if (n > 0) s_failLen += (n < room) ? n : room - 1;
}

// run.sh·runsp.sh 의 중단점 — done() 의 검사가 **끝난 뒤** 멈춘다. 종전엔 `break done` 이 함수 첫머리라 아래 두 관문이
// 요약(g_fail)에 한 번도 닿지 않았다(18차 · 음성대조로 발견).
extern "C" __attribute__((noinline)) void sim_done_stop() { g_stopMark = 2; asm volatile(""); }
extern "C" void done()
{
    // 차단이 켜진 채면 카드가 아예 안 읽혀 "거부/무동작" 만 보는 CHECK 가 조용히 초록이 된다(Z1 권고).
    // 문구는 짧게(.data 를 먹는다) — 실패 목록(g_failLog)에 `FAIL …` 로 찍힌다.
    if (g_powerCut) { ++g_fail; flog("power cut left on"); }   // 전원 차단이 켜진 채 끝났다(power_restore 누락)
    if (g_satAsk) { ++g_fail; flog("saturated log asked"); }   // 가득 찬 로그에 물은 판정은 헛초록일 수 있다
    if (g_simCut) { ++g_fail; flog("input cut"); }             // 시험이 준 입력이 가짜의 칸을 넘어 잘렸다
    if (g_loopCut) { ++g_fail; flog("loop cut"); }             // run_loops 의 loop 가 버튼 대기 한도에 끊겼다(그 loop 는 태그를 안 읽었다)
    sim_done_stop();
}

// ── 시간 ──
volatile uint32_t g_ms;
void sim_advance_ms(uint32_t ms) { g_ms += ms; }
unsigned long millis() { SIM_SP(); return ++g_ms; }            // 대기 루프가 끝나도록 호출마다 1ms
unsigned long micros() { SIM_SP(); return g_ms * 1000UL; }
void delay(unsigned long ms) { SIM_SP(); g_ms += ms; }
void delayMicroseconds(unsigned int) { SIM_SP(); }

// ── 핀·부저·버튼 ──
static uint16_t s_buzzPulse[64];
static uint8_t  s_buzzN;
static uint32_t s_buzzOnAt;
static bool     s_buzzOn;
void buzz_clear() { s_buzzN = 0; s_fullBuzz = false; }
uint8_t buzz_total()   // 길이와 무관한 펄스 수 — "무음" 판정용
{
    if (s_fullBuzz && g_satAsk < 255) ++g_satAsk;
    return s_buzzN;
}
uint8_t buzz_count(uint16_t pulseMs)
{
    if (s_fullBuzz && g_satAsk < 255) ++g_satAsk;   // 넘친 뒤의 횟수는 실제보다 적을 수 있다
    uint8_t n = 0;
    for (uint8_t i = 0; i < s_buzzN; ++i) if (s_buzzPulse[i] == pulseMs) ++n;
    return n;
}
void pinMode(uint8_t, uint8_t) { SIM_SP(); }
// 전원을 켠 직후: 출력 래치는 전부 LOW — RC522 의 RST 도 LOW 라 제품 Initialize 가 하드 리셋 갈래(HIGH + 50ms)를 탄다.
//  실물의 jmp 0 재시작(타입 변경 · PC 설정)은 래치가 HIGH 인 채라 소프트 리셋 갈래를 탄다 — 시험에서는 setup() 을 직접 다시 부르면 그 갈래다(t_ii20 ⑧f).
void sim_power_on_pins() { g_rc522RstHigh = false; }
void digitalWrite(uint8_t pin, uint8_t val)
{
    SIM_SP();
    if (pin == PIN_RESET)
    {
        const bool high = (val == HIGH);
        if (high && !g_rc522RstHigh) { g_rc522RstHigh = true; sim_chip_reset_released(); }
        else g_rc522RstHigh = high;
        return;
    }
    if (pin != PIN_BUZZER) return;
    if (val == HIGH && !s_buzzOn) { s_buzzOn = true; s_buzzOnAt = g_ms; }
    else if (val == LOW && s_buzzOn)
    {
        s_buzzOn = false;
        if (s_buzzN < 64) s_buzzPulse[s_buzzN++] = (uint16_t)(g_ms - s_buzzOnAt);
        else s_fullBuzz = true;
        if (g_onBuzzPulse) g_onBuzzPulse((uint16_t)(g_ms - s_buzzOnAt));
    }
}
void (*g_onBuzzPulse)(uint16_t pulseMs);
static char s_btn[256];
uint16_t g_minSP = 0xFFFF;
// ── AA3 스택 계측 ──
uint16_t g_spTopMax = 0;
uint16_t g_spMinAll = 0xFFFF;
uint16_t g_spDepthMax = 0;
uint16_t g_spCallBase = 0, g_spCallMin = 0xFFFF;
void sim_sp_enter()
{
    const uint16_t sp = SP;
    if (sp > g_spTopMax) g_spTopMax = sp;
    g_spCallBase = sp;
    g_spCallMin  = sp;
}
extern uint8_t _end;
static const uint8_t kPaintPat[4] = {0xA5, 0x5A, 0xC3, 0x3C};
void sim_paint()
{
    uint8_t *p = &_end;
    const uint16_t lim = (uint16_t)(SP - 32);
    for (uint16_t i = 0; (uint16_t)(uintptr_t)(p + i) < lim; ++i) p[i] = kPaintPat[i & 3];
}
uint16_t sim_paint_low()
{
    uint8_t *p = &_end;
    const uint16_t lim = (uint16_t)(SP - 32);
    for (uint16_t i = 0; (uint16_t)(uintptr_t)(p + i) < lim; ++i)
        if (p[i] != kPaintPat[i & 3]) return (uint16_t)(uintptr_t)(p + i);
    return lim;
}
void sim_sp_leave()
{
    if (g_spCallBase > g_spCallMin)
    {
        const uint16_t d = (uint16_t)(g_spCallBase - g_spCallMin);
        if (d > g_spDepthMax) g_spDepthMax = d;
    }
    g_spCallMin = 0xFFFF;
}
static uint16_t s_btnHead, s_btnLen;
static uint32_t s_btnIdleReads;
uint32_t g_btnIdleLimit = 30000;   // 메뉴 시한(60초=약 18만 회 읽기)을 보려면 시험에서 올린다
// 시각 지정 버튼: g_ms 가 atMs 에 이르면 그 버튼이 한 번 눌린 것으로 읽힌다(스크립트와 별개).
static char     s_btnAtChar;
static uint32_t s_btnAtMs;
void buttons_at(char btn, uint32_t atMs) { s_btnAtChar = btn; s_btnAtMs = atMs; }
// 버튼 붙잡기: g_ms < untilMs 동안 그 버튼이 매 읽기마다 LOW(붙은 채 고장·길게 누름).
static char     s_btnHoldChar;
static uint32_t s_btnHoldUntil;
void buttons_hold(char btn, uint32_t untilMs) { s_btnHoldChar = btn; s_btnHoldUntil = untilMs; }
void buttons_script(const char *seq)
{
    const size_t n = strlen(seq);
    if (n > sizeof(s_btn)) sim_cut();
    s_btnLen = (uint16_t)(n < sizeof(s_btn) ? n : sizeof(s_btn));
    
    memcpy(s_btn, seq, s_btnLen);
    s_btnHead = 0;
    s_btnIdleReads = 0;
}
int digitalRead(uint8_t pin)
{
    SIM_SP();
    const uint16_t sp = SP;   // 버튼을 읽는 자리(메뉴 루프)의 스택 깊이 기록
    if (sp < g_minSP) g_minSP = sp;
    char want = 0;
    if (pin == PIN_SELECT_BUTTON) want = 'S';
    else if (pin == PIN_LEFT_BUTTON) want = 'L';
    else if (pin == PIN_RIGHT_BUTTON) want = 'R';
    else if (pin == PIN_RESET) return g_rc522RstHigh ? HIGH : LOW;   // 출력 핀은 마지막으로 쓴 값이 읽힌다
    else return HIGH;
    if (s_btnHead < s_btnLen && s_btn[s_btnHead] == want)
    {
        ++s_btnHead;
        s_btnIdleReads = 0;
        return LOW;
    }
    if (s_btnAtChar == want && g_ms >= s_btnAtMs)
    {
        s_btnAtChar = 0;
        s_btnIdleReads = 0;
        return LOW;
    }
    if (s_btnHoldChar == want && g_ms < s_btnHoldUntil)
    {
        s_btnIdleReads = 0;
        return LOW;
    }
    // 소문자('s','l','r') = 그 버튼이 "안 눌린 것"으로 한 번 읽힌다 — 눌렀다 뗐다 다시 누르는 순서를 표현한다.
    if (s_btnHead < s_btnLen && s_btn[s_btnHead] == static_cast<char>(want + 32))
    {
        ++s_btnHead;
        s_btnIdleReads = 0;
        return HIGH;
    }
    // 스크립트가 끝났는데 UI 가 계속 버튼을 기다리면 시험을 끊는다.
    if (s_btnHead >= s_btnLen && s_btnLen != 0 && ++s_btnIdleReads > g_btnIdleLimit && g_resetArmed)
        longjmp(g_resetJmp, 2);
    return HIGH;
}

// ── soft reset 가로채기 ── (제품 AvrUtil.cpp 의 정의는 빌드 때 다른 이름으로 돌려 둔다)
#include "TraceQ_Arduino/avr/AvrUtil.hpp"
jmp_buf g_resetJmp;
bool g_resetArmed;
uint16_t g_resetCount;
[[noreturn]] void util_soft_reset()
{
    ++g_resetCount;
    if (g_resetArmed) longjmp(g_resetJmp, 1);
    for (;;) {}
}

// ── 시리얼 ──
char g_serialOut[2048];
static uint16_t s_outLen;
static char s_in[600];
static uint16_t s_inHead, s_inLen;
// 도착 시각이 있는 입력 — 조각 k 는 s_chunkAt[k] 가 되어야 읽힌다(없으면 전부 즉시).
static uint16_t s_chunkEnd[8];
static uint32_t s_chunkAt[8];
static uint8_t  s_chunks;
void serial_inject(const char *s, size_t n)
{
    if (n > sizeof(s_in)) { n = sizeof(s_in); sim_cut(); }
    memcpy(s_in, s, n);
    s_inHead = 0;
    s_inLen = (uint16_t)n;
    s_chunks = 0;
}
void serial_queue(const char *s, size_t n, uint32_t atMs)
{
    if (s_inHead >= s_inLen) { s_inHead = s_inLen = 0; s_chunks = 0; }
    if (s_chunks >= 8 || s_inLen + n > sizeof(s_in)) { sim_cut(); return; }
    memcpy(s_in + s_inLen, s, n);
    s_inLen = (uint16_t)(s_inLen + n);
    s_chunkEnd[s_chunks] = s_inLen;
    s_chunkAt[s_chunks++] = atMs;
}
static uint16_t in_ready_end()
{
    if (s_chunks == 0) return s_inLen;
    uint16_t e = 0;
    for (uint8_t i = 0; i < s_chunks && s_chunkAt[i] <= g_ms; ++i) e = s_chunkEnd[i];
    return e;
}
void HardwareSerial::begin(unsigned long, byte) {}
void HardwareSerial::end() {}
int HardwareSerial::available() { SIM_SP(); const uint16_t e = in_ready_end(); return e > s_inHead ? e - s_inHead : 0; }
int HardwareSerial::peek() { SIM_SP(); return s_inHead < in_ready_end() ? (uint8_t)s_in[s_inHead] : -1; }
int HardwareSerial::read() { SIM_SP(); return s_inHead < in_ready_end() ? (uint8_t)s_in[s_inHead++] : -1; }
int HardwareSerial::availableForWrite() { SIM_SP(); return 64; }
void HardwareSerial::flush() { SIM_SP(); }
size_t HardwareSerial::write(uint8_t c)
{
    SIM_SP();
    if (c == 0) c = 0x7F;   // NUL 을 그대로 두면 그 뒤가 serial_has 에 안 보인다
    if (s_outLen < sizeof(g_serialOut) - 1) g_serialOut[s_outLen++] = (char)c;
    else s_fullSerial = true;
    g_serialOut[s_outLen] = 0;
    return 1;
}
HardwareSerial Serial(&UBRR0H, &UBRR0L, &UCSR0A, &UCSR0B, &UCSR0C, &UDR0);

// ── EEPROM (RAM) ──
static uint8_t s_eeprom[4096];
uint8_t eeprom_read_byte(const uint8_t *p) { SIM_SP(); return s_eeprom[(uint16_t)(uintptr_t)p & 0x0FFF]; }
int32_t  g_eepromCutAfter = -1;
uint32_t g_eepromWrites;
bool     g_powerCut;
void power_restore() { g_powerCut = false; g_eepromCutAfter = -1; g_eepromWrites = 0; }
void eeprom_write_byte(uint8_t *p, uint8_t v)
{
    SIM_SP();
    if (g_powerCut) return;
    if (g_eepromCutAfter >= 0 && g_eepromWrites >= (uint32_t)g_eepromCutAfter) { g_powerCut = true; return; }
    ++g_eepromWrites;
    s_eeprom[(uint16_t)(uintptr_t)p & 0x0FFF] = v;
}

// ── LCD ──
char g_lcdLog[1536];
static uint16_t s_lcdLen;
static void lcd_put(char c)
{
    if (c == 0) c = 0x7F;   // NUL 을 그대로 두면 그 뒤가 lcd_has 에 안 보인다
    if (s_lcdLen < sizeof(g_lcdLog) - 1) g_lcdLog[s_lcdLen++] = c;
    else s_fullLcd = true;
    g_lcdLog[s_lcdLen] = 0;
}
// ── 표시 격자 20x4 — g_lcdLog 는 '쓴 것' 이고 이쪽은 '지금 화면에 있는 것'(잔상 판정) ──
static char s_grid[4][20];
static uint8_t s_gCol, s_gRow;
static void grid_clear()
{
    for (uint8_t r = 0; r < 4; ++r) for (uint8_t c = 0; c < 20; ++c) s_grid[r][c] = ' ';
    s_gCol = 0; s_gRow = 0;
}
const char *lcd_row(uint8_t row)
{
    static char buf[21];
    for (uint8_t c = 0; c < 20; ++c)
    {
        const char ch = (row < 4) ? s_grid[row][c] : ' ';
        buf[c] = (ch == 0) ? ' ' : ch;
    }
    buf[20] = 0;
    return buf;
}
LiquidCrystal_I2C::LiquidCrystal_I2C(uint8_t a, uint8_t c, uint8_t r) : _Addr(a), _cols(c), _rows(r) {}
void LiquidCrystal_I2C::init() { SIM_SP(); grid_clear(); }          // 실물 init 은 begin→clear 로 DDRAM 을 지운다
void LiquidCrystal_I2C::backlight() { SIM_SP(); }
void LiquidCrystal_I2C::clear() { SIM_SP(); lcd_put('|'); grid_clear(); }
void LiquidCrystal_I2C::setCursor(uint8_t col, uint8_t row) { SIM_SP(); lcd_put('|'); s_gCol = col; s_gRow = row; }
#ifdef HH2_DWELL
// ── HH2 계측: 2행(알림 줄)에 글자가 남아 있던 시간(ms) ──
// ★이 블록은 -DHH2_DWELL 빌드에서만 들어간다 — 무조건 넣으면 정적 RAM 관문(28000B)을 t_a4 가 넘는다.
// 알림 함수는 모두 clear_line(2) → print → 부저/지연 → clear_line(2) 이므로
// "빈칸 → 글자" 에서 시각을 잡고 "글자 → 빈칸" 에서 그 차를 적는다.
static uint32_t s_r2At;        // 글자가 나타난 g_ms
static bool     s_r2On;        // 지금 글자가 있나
static uint32_t s_r2Dwell[8];  // 최근 8회
static uint8_t  s_r2N;
static char     s_r2Text[8][21];
static char     s_r2Best[21];  // 빈칸 아닌 글자를 쓴 마지막 시점의 2행
static bool row2_blank()
{
    for (uint8_t c = 0; c < 20; ++c) { const char ch = s_grid[2][c]; if (ch != ' ' && ch != 0) return false; }
    return true;
}
static void row2_track()
{
    const bool blank = row2_blank();
    if (!s_r2On && !blank) { s_r2On = true; s_r2At = g_ms; }
    else if (s_r2On && blank)
    {
        s_r2On = false;
        if (s_r2N < 8) { memcpy(s_r2Text[s_r2N], s_r2Best, 21); s_r2Dwell[s_r2N++] = g_ms - s_r2At; }
        else sim_cut();
    }
}
void dwell_clear() { s_r2N = 0; s_r2On = !row2_blank(); s_r2At = g_ms; }
uint8_t  dwell_count() { return s_r2N; }
uint32_t dwell_ms(uint8_t i) { return (i < s_r2N) ? s_r2Dwell[i] : 0; }
const char *dwell_text(uint8_t i) { return (i < 8) ? s_r2Text[i] : ""; }
#endif   // HH2_DWELL

size_t LiquidCrystal_I2C::write(uint8_t c)
{
    SIM_SP();
    lcd_put((char)c);
    if (s_gRow < 4 && s_gCol < 20) s_grid[s_gRow][s_gCol++] = (char)c;
#ifdef HH2_DWELL
    if (s_gRow == 2)
    {
        if (c != ' ') memcpy(s_r2Best, lcd_row(2), 21);   // 지우기(공백 20칸)로는 갱신되지 않는다
        row2_track();
    }
#endif
    return 1;
}

void logs_clear()
{
    s_lcdLen = 0; g_lcdLog[0] = 0; s_fullLcd = false;
    s_outLen = 0; g_serialOut[0] = 0; s_fullSerial = false;
    buzz_clear();
}
// 가득 찬 로그에서 "없다" 는 잘린 뒤쪽에 있었을 수 있다 — 그 질문을 센다("있다" 는 포화와 무관하게 참)
bool lcd_has(const char *s)
{
    const bool has = strstr(g_lcdLog, s) != nullptr;
    if (!has && s_fullLcd && g_satAsk < 255) ++g_satAsk;
    return has;
}
bool serial_has(const char *s)
{
    const bool has = strstr(g_serialOut, s) != nullptr;
    if (!has && s_fullSerial && g_satAsk < 255) ++g_satAsk;
    return has;
}

// ── RTC (DS3231) ──
static DateTime s_rtcBase(2026, 9, 22, 10, 0, 0);
static uint32_t s_rtcSetMs;
bool g_rtcLostPower;
void rtc_set(const DateTime &dt) { s_rtcBase = dt; s_rtcSetMs = g_ms; }
DateTime rtc_now_sim() { return s_rtcBase + TimeSpan((int32_t)((g_ms - s_rtcSetMs) / 1000UL)); }
bool RTC_DS3231::begin(TwoWire *) { return true; }
bool RTC_DS3231::lostPower() { SIM_SP(); return g_rtcLostPower; }
void RTC_DS3231::adjust(const DateTime &dt) { SIM_SP(); if (g_powerCut) return; rtc_set(dt); g_rtcLostPower = false; }
DateTime RTC_DS3231::now() { SIM_SP(); return rtc_now_sim(); }
void RTC_DS3231::writeSqwPinMode(Ds3231SqwPinMode) { SIM_SP(); }
void RTC_DS3231::disableAlarm(uint8_t) { SIM_SP(); }
void RTC_DS3231::clearAlarm(uint8_t) { SIM_SP(); }

// ── SPI (RC522 는 가짜라 버스 불필요) ──
#include <SPI.h>
void SPIClass::begin() {}
SPIClass SPI;
