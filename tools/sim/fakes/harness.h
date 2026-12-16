#pragma once
// 펌웨어 시뮬레이터 시험 장치 — 하드웨어에 닿는 함수만 가짜, 제품 코드는 실물.
#include <Arduino.h>
#include <RTClib.h>
#include <setjmp.h>

// ── 카드 모델 (ISO14443-3 상태 + MIFARE Classic 인증) ──
enum SimCardState : uint8_t { CARD_OFF, CARD_IDLE, CARD_READY, CARD_ACTIVE, CARD_AUTH, CARD_HALT };

struct SimCard
{
    uint8_t uid[4];
    uint8_t sak;
    uint8_t data[64][16];
    uint8_t keyA[16][6];
    uint8_t keyB[16][6];
    bool    keyBAuth[16];     // KEY_B 로 인증 가능한가(공장 트레일러는 불가)
    // 고장 주입
    int16_t failAuthAt;       // n번째 인증 시도를 실패시킨다(카드 → IDLE). 0=없음
    int16_t failWriteAt;      // n번째 쓰기를 실패시킨다(카드 → IDLE). 0=없음
    uint8_t failWriteTimes;   // failWriteAt 부터 연이어 실패시킬 쓰기 수(0·1 = 그 한 번 — 2.2.42 부터 리더가 같은 태그를 다시 골라 재시도해 회복된다).
                              //   "카드는 그대로인데 그 쓰기가 끝내 안 된다" 는 3(쓰기 재시도 수)
    bool    leaveAtFail;      // failWriteAt 의 쓰기에서 태그가 필드를 떠난다 — "접촉이 끊겼다"(다시 고르기도 실패)
    int16_t nackBlock;        // 이 블록 쓰기만 NACK(데이터 안 씀) — 카드는 AUTH 로 **산다**(다음 블록 쓰기 성공).
                              //   README 가정 ③("NACK → IDLE" = failWriteAt)의 **반대** — 도구 안에서 갈린다 · 실기 미확인. -1=없음
    uint8_t nackBlockSkip;    // 그 블록의 처음 n회 쓰기는 통과(검증 재기록 뒤부터 실패시킬 때)
    int16_t removeAfterOps;   // 인증·읽기·쓰기 n회 뒤 필드 이탈. 0=없음
    uint16_t awayMs;          // removeAfterOps 로 떠난 태그가 이 ms 뒤 돌아온다(전원 다시 받음 → IDLE) — 가장자리에서 잡힌 태그가 가까워짐. 0=영영 떠남
    int16_t readErrBlock;     // 이 블록 읽기를 리더 쪽 오류로(카드 상태 유지). -1=없음
    uint8_t readErrTimes;     // 위 오류 횟수
    uint8_t readErrSkip;      // 그 블록의 처음 n회 읽기는 통과시킨 뒤 오류(예: 쓰기 확인 읽기만 실패)
    bool    loseHalt;         // 다음 HaltA 프레임 유실
    // 계수
    uint16_t authCount, writeCount, readCount, opCount;
};

extern SimCard *g_card;            // 필드 위 카드(없으면 nullptr)
extern SimCardState g_cardState;
extern bool g_readerCrypto;
extern uint8_t  g_versionReg;      // 0x00·0xFF = 죽은 리더(제품이 Reinitialize 를 탄다)
extern uint16_t g_versionReads;    // VersionReg 를 읽은 횟수(판정과 보고가 같은 읽기인지 잰다)
void sim_version_seq(uint8_t first, uint8_t second);   // 다음 두 번의 VersionReg 읽기 값(그 뒤는 g_versionReg) — 콘넥터 떨림
void sim_reader_power_cycle();     // 모듈 전원이 나갔다 들어옴 — 칩 설정이 리셋값(안테나 OFF · 다시 초기화해야 카드가 응답)
void sim_reader_half_init();       // 재초기화가 반만 닿은 칩 — 안테나 비트만 켜짐(다시 초기화해야 카드가 응답)
void sim_reader_lose_first_write();// 초기화의 첫 쓰기(TMode)만 빠진 칩 — 카드는 응답하지만 설정 판정은 거짓
void sim_reader_drop_cfg(uint8_t which);   // Initialize 의 쓰기 하나만 빠진 칩(1 TxASK · 2 안테나 · 3 TMode · 4 TPrescaler · 5 TReloadH · 6 TReloadL · 7 Mode · 8 TMode 값 틀림 · 9 RFCfg 수신 감도)
extern bool g_cfgUnreadable;       // 설정 레지스터가 되읽히지 않는 칩(동작은 한다)
extern uint16_t g_softResets;      // 소프트 리셋을 시도한 횟수(죽은 버스에 쓴 것 포함)
extern bool g_rc522RstHigh;        // RC522 RST 핀 — LOW 면 칩이 리셋에 잡혀 있다(전원 켠 직후)
void sim_chip_reset_released();    // RST LOW → HIGH (fake_hw 가 부른다)
void sim_power_on_pins();          // 전원을 켠 직후의 핀 상태(RST LOW) — boot()/hard_reset() 이 부른다. util_soft_reset(jmp 0)은 핀을 안 바꾼다
extern uint16_t g_fieldDrop;       // 리더 소프트 리셋으로 카드가 전원을 잃은 횟수
void sim_field_drop();

void card_init_traceq(SimCard &c, uint8_t uidLast);   // TraceQ 키 태그(데이터 0)
void card_init_foreign(SimCard &c, uint8_t uidLast);  // 키가 다른 MIFARE 카드
void card_place(SimCard *c);                          // 필드 진입(전원 인가 → IDLE)
void card_remove();                                   // 필드 이탈
extern SimCard *g_cardB; extern SimCardState g_cardStateB;   // 두 번째 카드(겹쳐 올림 — 출입카드+스코프)
void card_place2(SimCard *c);
void card_remove2();
extern uint16_t g_noCardOps;        // 태그가 없는데 시도한 인증·읽기·쓰기 수 — 실물은 하나마다 응답 시한(25ms)을 기다린다
extern uint16_t g_wakeups;          // WUPA 를 보낸 횟수 — 떠난 태그를 다시 고르려고 기다린 수(2.2.42 · 동작마다 기다리지 않는가)

// ── 시간 ──
extern volatile uint32_t g_ms;
void sim_advance_ms(uint32_t ms);
void rtc_set(const DateTime &dt);
DateTime rtc_now_sim();
extern bool g_rtcLostPower;
// 전원 차단 주입 — EEPROM 바이트 쓰기 N번까지만 남고 그 뒤는 전부 사라진다(카드 op·RTC adjust 도 막힌다).
extern int32_t  g_eepromCutAfter;   // -1 = 끔
extern uint32_t g_eepromWrites;     // 실제로 써진 바이트 수
extern bool     g_powerCut;
void power_restore();               // 차단 해제(시험이 hard_reset 앞에 부른다)

// ── LCD·시리얼·부저 기록 ──
extern char g_lcdLog[1536];
extern char g_serialOut[2048];
void logs_clear();
extern uint8_t g_satAsk;   // 가득 찬 로그에 물은 횟수 — 0 이 아니면 done() 이 빨강(18차)
extern uint8_t g_satLog;   // tlog 한 줄이 잘린 횟수(run.sh 가 알린다)
extern uint8_t g_simCut;   // 시험 입력이 가짜의 칸을 넘어 잘린 횟수(buttons_script 256자 · serial_inject 600B · serial_queue 8조각 · dwell 8칸) — done() 이 빨강
extern uint8_t g_loopCut;  // run_loops 의 loop 가 버튼 대기 한도(g_btnIdleLimit)에 끊긴 횟수 — done() 이 빨강(끊긴 loop 는 태그를 안 읽는다)
bool lcd_has(const char *s);
const char *lcd_row(uint8_t row);   // 20자 + NUL — 실제 화면 한 행(잔상 판정)
bool serial_has(const char *s);
void serial_inject(const char *s, size_t n);
void serial_queue(const char *s, size_t n, uint32_t atMs);   // g_ms 가 atMs 가 되어야 읽히는 조각
uint8_t buzz_count(uint16_t pulseMs);   // 길이가 pulseMs 인 부저 펄스 수
uint8_t buzz_total();                   // 길이와 무관한 부저 펄스 수("무음" 판정)
void buzz_clear();
extern void (*g_onBuzzPulse)(uint16_t pulseMs);   // 부저 펄스가 끝날 때마다(시험이 "소리 나는 동안" 태그를 움직인다 · 2.2.42)

// ── 소리·글자 계측: 2행 알림 글자가 화면에 남아 있던 시간 ──
//  -DHH2_DWELL 빌드에서만 정의된다(정적 RAM 관문 28000B 를 t_a4 가 넘는다) — 쓰는 시험은 t_hh2* 뿐이다.
#ifdef HH2_DWELL
void dwell_clear();
uint8_t  dwell_count();
uint32_t dwell_ms(uint8_t i);
const char *dwell_text(uint8_t i);
#endif

// ── 버튼 스크립트 (LOW=눌림) ──
void buttons_script(const char *seq);            // 'L','S','R' = 한 번 누름 · 소문자 'l','s','r' = 그 버튼을 한 번 안 눌린 것으로 읽음
void buttons_at(char btn, uint32_t atMs);        // g_ms 가 atMs 에 이르면 그 버튼('S','L','R')이 한 번 눌린다(한 칸 — 다시 부르면 앞 것을 갈아 끼운다)
void buttons_hold(char btn, uint32_t untilMs);   // g_ms < untilMs 동안 그 버튼이 계속 눌린 채(붙은 채 고장·길게 누름)
extern uint32_t g_btnIdleLimit;        // 스크립트 소진 뒤 이만큼 더 읽으면 시험을 끊는다(기본 30000)
extern uint16_t g_minSP;                // 버튼 읽는 자리에서 본 최저 SP

// ── AA3 스택 계측 ──  (SP 는 데이터공간 주소. 스택은 아래로 자란다)
extern uint16_t g_spTopMax;    // GUARDED 진입 때 본 SP 중 **가장 높은** 값(가장 얕은 호출 기점)
extern uint16_t g_spMinAll;    // 가짜 하드웨어 함수에서 본 **가장 낮은** SP (전 구간)
extern uint16_t g_spDepthMax;  // 한 번의 loop()/serialEvent() 호출이 쓴 최대 바이트(가짜 표본 기준)
extern uint16_t g_spCallBase, g_spCallMin;
void sim_sp_enter();
void sim_paint();          // _end ~ SP-32 를 무늬로 칠한다
uint16_t sim_paint_low();  // 무늬가 깨진 가장 낮은 주소(=스택 최대 침투)
void sim_sp_leave();
#define SIM_SP() do { const uint16_t _sp = SP; if (_sp < g_spMinAll) g_spMinAll = _sp;                       if (_sp < g_spCallMin) g_spCallMin = _sp; } while (0)

// ★한계(AA1 P3-11): `hard_reset` 은 setup() 을 다시 부르지만 **함수 안 static·파일 스코프 변수를 되살리지 않는다**
//   (실칩은 리셋에 .data/.bss 가 초기화된다 · 시뮬(RAM 0x200~0x7FFF, 31.5KB)은 복원하지 않는다 —
//   `.bss` 는 시험 시작 때 crt 가 한 번만 0 으로 만들고 `.data` 는 run.sh 가 main 진입 때 한 번만 채운다).
//   리셋으로 지워지는 것을 전제하는 시험은 그 상태를 **직접** 되돌려 놓아야 한다 — 안 하면 헛초록·헛빨강이 난다.

// ── soft reset 가로채기 ──
extern jmp_buf g_resetJmp;
extern bool g_resetArmed;
extern uint16_t g_resetCount;

// ── 결과 ──
extern char g_log[4096];
// ★실패 줄은 **따로** 모은다 — g_log 가 가득 차면 PASS 에 밀려 FAIL 이름이 통째로 사라진다(진단 불가).
extern char g_failLog[1024];
extern uint16_t g_pass, g_fail;
void tlog(const char *fmt, ...);
void flog(const char *name);
#define CHECK(cond, name) do { if (cond) { ++g_pass; tlog("PASS %s\n", name); } \
                               else { ++g_fail; tlog("FAIL %s\n", name); flog(name); } } while (0)
extern "C" void done() __attribute__((noinline));
