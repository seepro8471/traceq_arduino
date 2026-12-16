// MFRC522 의 가짜 정의 — 실제 헤더(lib\MFRC522\MFRC522.h)의 멤버 함수를 카드 모델로 구현.
// 모델 규칙(ISO14443-3 · MIFARE Classic):
//  - REQA 는 IDLE 카드만 응답(→READY). HALT 는 무응답. READY/ACTIVE/AUTH 카드는 예상 밖 명령 → IDLE, 무응답.
//  - 리더가 암호 상태면 평문 명령이 깨진다(카드 → IDLE).
//  - 인증 실패·`failWriteAt` 쓰기 실패 → 카드 IDLE. `nackBlock`·KEY_A 트레일러 쓰기 NACK 은 카드 상태 유지(AUTH)
//    — 같은 NACK 에 두 모델(README 가정 ③ · 실기 미확인). 리더 쪽 수신 오류(readErr)는 카드 상태를 바꾸지 않는다.
//  - 2.2.42 부터 제품은 카드 쪽 오류 뒤 같은 태그를 WUPA 로 다시 골라 재시도한다 — 한 번짜리 고장은 회복된다.
//    끝내 실패해야 하는 시험은 `failWriteTimes`(카드는 그대로 · 쓰기만 이어서 거절) 또는 `leaveAtFail`(접촉이 끊김)을 쓴다.
//  - HLTA 는 ACTIVE(평문)·AUTH(암호) 카드에만 듣는다.
#include "harness.h"
#include <MFRC522.h>
#include <string.h>

SimCard *g_card;
SimCardState g_cardState = CARD_OFF;
bool g_readerCrypto;
static int8_t s_authSector = -1;
static bool   s_authKeyB;   // 마지막 인증이 KEY_B 였나 — 트레일러 쓰기 규칙에 쓴다

static const uint8_t kTraceQKey[6] = {0x90, 0x25, 0x84, 0x71, 0x84, 0x72};

static void card_common(SimCard &c, uint8_t uidLast)
{
    memset(&c, 0, sizeof(c));
    c.uid[0] = 0x11; c.uid[1] = 0x22; c.uid[2] = 0x33; c.uid[3] = uidLast;
    c.sak = 0x08;
    c.readErrBlock = -1;
    c.nackBlock = -1;
    for (uint8_t s = 0; s < 16; ++s) memset(c.keyA[s], 0xFF, 6);
}
void card_init_traceq(SimCard &c, uint8_t uidLast)
{
    card_common(c, uidLast);
    for (uint8_t s = 0; s < 16; ++s)
    {
        memcpy(c.keyB[s], kTraceQKey, 6); c.keyBAuth[s] = true;
        c.data[s * 4 + 3][6] = 0x0F; c.data[s * 4 + 3][7] = 0x00; c.data[s * 4 + 3][8] = 0xFF;   // 접근조건 011 바이트(실물과 같게)
    }
}
void card_init_foreign(SimCard &c, uint8_t uidLast)
{
    card_common(c, uidLast);
    for (uint8_t s = 0; s < 16; ++s)
    {
        memset(c.keyB[s], 0xA5, 6); c.keyBAuth[s] = false;   // 공장 운송 접근조건(FF 07 80): KEY_A 로 전부 쓰기 가능
        c.data[s * 4 + 3][6] = 0xFF; c.data[s * 4 + 3][7] = 0x07; c.data[s * 4 + 3][8] = 0x80;
    }
}
static uint32_t s_awayUntil;   // 0 이 아니면 g_card 는 잠깐 필드 밖(awayMs) — 그 시각에 IDLE 로 돌아온다
void card_place(SimCard *c) { g_card = c; g_cardState = CARD_IDLE; s_awayUntil = 0; }
void card_remove() { g_card = nullptr; g_cardState = CARD_OFF; s_awayUntil = 0; }
static bool card_away()   // 잠깐 떠난 태그가 아직 밖인가(돌아올 시각이 지났으면 IDLE 로 되돌린다)
{
    if (s_awayUntil == 0) return false;
    if ((int32_t)(g_ms - s_awayUntil) < 0) return true;
    s_awayUntil = 0;
    if (g_card) g_cardState = CARD_IDLE;
    return false;
}
// ── 두 번째 카드(겹쳐 올림) ──
SimCard *g_cardB;
SimCardState g_cardStateB = CARD_OFF;
void card_place2(SimCard *c) { g_cardB = c; g_cardStateB = CARD_IDLE; }
void card_remove2() { g_cardB = nullptr; g_cardStateB = CARD_OFF; }
static void swap_cards()
{
    SimCard *t = g_card; g_card = g_cardB; g_cardB = t;
    SimCardState st = g_cardState; g_cardState = g_cardStateB; g_cardStateB = st;
}
// 응답 후보가 아닌 카드가 받은 예상 밖 명령: HALT 는 그대로, 그 밖은 IDLE
static void other_idle()
{
    if (g_cardB && g_cardStateB != CARD_HALT && g_cardStateB != CARD_OFF) g_cardStateB = CARD_IDLE;
}
static bool can_answer(SimCard *c, SimCardState st, bool wupa)
{
    return c != nullptr && (st == CARD_IDLE || (wupa && st == CARD_HALT));
}

// ── 리더 칩 모형(18차) ── 실물 MFRC522: 전원 재인가·소프트 리셋 뒤 TxControlReg = 0x80(안테나 OFF) → 카드는 응답하지 못한다.
//  PCD_AntennaOn 이 TxControlReg 를 읽어 하위 두 비트가 꺼져 있으면 켠다. 죽은 버스(g_versionReg 0x00/0xFF)는 쓰기를 못 듣고
//  읽으면 그 값이 나온다. 종전 가짜는 안테나가 없어 "살아난 뒤 초기화가 없다" 를 볼 수 없었다(VI-A·VI-E·VI-J).
static uint8_t s_txControl = 0x80;
static uint8_t s_txAsk;       // TxASKReg — 리셋값 0x00. 제품 Initialize 가 0x40(100% ASK)을 써야 카드와 통신이 된다
static uint8_t s_tMode;       // TModeReg — 리셋값 0x00. 제품 Initialize 의 **첫 쓰기**(TAuto 0x80)
// 타이머(TPrescaler·TReloadH/L)와 ModeReg(CRC 초기값)도 제품 Initialize 가 쓴 값이어야 통신이 된다(19차 — 안 보면 그 줄들을 지워도 초록이었다).
static uint8_t s_tPrescaler, s_tReloadH, s_tReloadL;
static uint8_t s_mode = 0x3F;
static uint8_t s_rfCfg = 0x48;   // RFCfgReg — 리셋값 0x48(33dB). 수신 감도는 통신 가부에 안 닿는다(가짜는 거리가 없다) — 설정 판정만 본다
static void chip_reset_values()
{
    s_txControl = 0x80; s_txAsk = 0; s_tMode = 0;
    s_tPrescaler = s_tReloadH = s_tReloadL = 0; s_mode = 0x3F; s_rfCfg = 0x48;
}
// 리셋 직후의 칩은 쓰기를 못 듣는다(19차) — 소프트 리셋은 CommandReg 의 PowerDown 비트가 내려갈 때까지(제품 pcdSoftReset 이 기다린다),
//  하드 리셋(RST↑)은 발진이 설 때까지(38ms · 제품은 delay(50)). 그 대기를 빼면 초기화 쓰기가 버려져 카드를 못 읽는다.
static uint8_t  s_softBusy;   // PowerDown 이 서 있는 것으로 읽힐 남은 CommandReg 읽기 수
static bool     s_hardBusy;
static uint32_t s_hardAt;
static bool chip_busy()
{
    if (s_hardBusy && (uint32_t)(g_ms - s_hardAt) >= 38) s_hardBusy = false;
    return s_hardBusy || s_softBusy != 0;
}
// RST 핀이 LOW 면 칩은 리셋에 잡혀 있다(SPI 무응답) — 전원을 켠 직후의 상태. 제품 Initialize 가 HIGH 로 올려야 살아난다(19차).
bool g_rc522RstHigh;
static bool reader_dead() { return !g_rc522RstHigh || g_versionReg == 0x00 || g_versionReg == 0xFF; }
static uint8_t dead_value() { return g_rc522RstHigh ? g_versionReg : 0x00; }
// 설정 레지스터가 되읽히지 않는 칩(쓰기는 닿아 동작은 한다) — 제품의 설정 판정이 이런 칩에서 매 loop 재초기화가 되지 않는지 본다(19차).
bool g_cfgUnreadable;
// 소프트 리셋을 **시도한** 횟수(죽은 버스에 쓴 것도 센다 — 죽은 동안의 재초기화를 본다)
uint16_t g_softResets;
// 카드가 응답하려면 안테나가 켜져 있고 **초기화 설정도** 들어가 있어야 한다 — 안테나 비트만으로는 부족하다.
//  TAuto 가 꺼져 있으면 타이머 값은 안 쓰인다(무응답이 느릴 뿐 통신은 된다 — sim_reader_lose_first_write 의 칩).
static bool timer_ok() { return (s_tMode & 0x80) == 0 || (s_tMode == 0x80 && s_tPrescaler == 0xA9 && s_tReloadH == 0x03 && s_tReloadL == 0xE8); }
static bool antenna_on()
{
    return !reader_dead() && (s_txControl & 0x03) == 0x03 && (s_txAsk & 0x40) != 0 && s_mode == 0x3D && timer_ok();
}

uint16_t g_noCardOps;
static bool card_op()   // 인증·읽기·쓰기 1회. false = 카드가 이미 없다
{
    if (g_card == nullptr || g_powerCut || !antenna_on() || card_away()) { ++g_noCardOps; return false; }
    ++g_card->opCount;
    if (g_card->removeAfterOps && g_card->opCount > (uint16_t)g_card->removeAfterOps)
    {
        if (g_card->awayMs)
        {
            g_card->removeAfterOps = 0;
            g_cardState = CARD_OFF;
            s_awayUntil = g_ms + g_card->awayMs;
            if (s_awayUntil == 0) s_awayUntil = 1;
            ++g_noCardOps;
            return false;
        }
        card_remove();
        ++g_noCardOps;
        return false;
    }
    return true;
}
static void card_idle() { if (g_card && !s_awayUntil) g_cardState = CARD_IDLE; s_authSector = -1; }

MFRC522::MFRC522(byte, byte) {}
// 죽은 리더 흉내(0x00/0xFF) → 제품이 Reinitialize() 를 탄다.
uint8_t g_versionReg = 0x92;
// 죽은 loop 의 재초기화가 살아나는 순간에 걸쳐 **끝자락(안테나 켜기)만 닿은** 칩 — 안테나 비트는 켜졌는데 나머지 설정은 리셋값.
//  설정 비트 검사(TxControl)로는 못 잡고, "살아난 첫 loop 에 다시 초기화" 만이 고친다(18차 · sim_reader_half_init).
void sim_reader_half_init()
{
    chip_reset_values();
    s_txControl = 0x83;
    sim_field_drop();
}
// 초기화의 앞쪽만 빠진 칩 — TxASK·안테나는 들어갔는데 첫 쓰기(TMode)가 안 닿았다(카드는 응답한다 · 설정 판정만 거짓)
void sim_reader_lose_first_write() { s_tMode = 0; }
// Initialize 의 쓰기 하나만 빠진 칩(1 TxASK · 2 안테나 · 3 TMode · 4 TPrescaler · 5 TReloadH · 6 TReloadL · 7 Mode) — 카드가 응답하지 않는다
void sim_reader_drop_cfg(uint8_t which)
{
    switch (which)
    {
    case 1: s_txAsk = 0; break;
    case 3: s_tMode = 0; break;
    case 4: s_tPrescaler = 0; break;
    case 5: s_tReloadH = 0; break;
    case 6: s_tReloadL = 0; break;
    case 7: s_mode = 0x3F; break;
    case 8: s_tMode = 0x8D; break;   // TAuto 는 켜졌는데 프리스케일러 상위 비트가 틀린 값 — 비트만 보면 못 가른다
    case 9: s_rfCfg = 0x48; break;   // 수신 감도만 리셋값(33dB) — 태그는 읽히지만 설정 판정이 알아야 한다
    default: s_txControl = 0x80; break;
    }
    sim_field_drop();
}
// RST 핀이 LOW → HIGH: 칩이 리셋에서 풀려난다(레지스터는 리셋값). fake_hw 의 digitalWrite 가 부른다.
void sim_chip_reset_released()
{
    chip_reset_values();
    s_softBusy = 0; s_hardBusy = true; s_hardAt = g_ms;
    if (g_card != nullptr) g_cardState = CARD_IDLE;
    if (g_cardB != nullptr) g_cardStateB = CARD_IDLE;
    g_readerCrypto = false;
    s_authSector = -1;
}
// VersionReg 읽기를 차례로 지정한다(다 쓰면 g_versionReg) — 제품은 loop 당 한 번 읽으므로 두 loop 에 걸친 떨림이 된다(부팅은 죽음이면 두 번 읽는다).
static uint8_t s_versionSeq[4];
static uint8_t s_versionSeqN, s_versionSeqAt;
uint16_t g_versionReads;
void sim_version_seq(uint8_t a, uint8_t b)
{
    s_versionSeq[0] = a; s_versionSeq[1] = b; s_versionSeqN = 2; s_versionSeqAt = 0;
}
// RC522 소프트 리셋은 TxControlReg 를 초기값(안테나 OFF)으로 되돌린다 → 올려 둔 카드가 전원을 잃고
// 정지(HALT)가 풀린다. 실물 데이터시트 근거(4차 B 갈래). 횟수는 g_fieldDrop.
uint16_t g_fieldDrop;
void sim_field_drop()
{
    ++g_fieldDrop;
    if (g_card != nullptr) g_cardState = CARD_IDLE;
    if (g_cardB != nullptr) g_cardStateB = CARD_IDLE;
    g_readerCrypto = false;
    s_authSector = -1;
}
// 모듈 전원이 나갔다 들어왔다 — 칩 설정이 리셋값으로(안테나 OFF). VersionReg 는 g_versionReg 그대로(호출자가 죽음 표본을 따로 준다).
void sim_reader_power_cycle()
{
    chip_reset_values();
    sim_field_drop();
}
void MFRC522::PCD_WriteRegister(byte reg, byte val)
{
    SIM_SP();
    if (reg == CommandReg && val == PCD_SoftReset && g_softResets < 0xFFFF) ++g_softResets;
    if (reader_dead()) return;                       // 죽은 버스 — 쓰기가 닿지 않는다
    if (reg == CommandReg && val == PCD_SoftReset) { chip_reset_values(); s_softBusy = 3; sim_field_drop(); return; }
    if (chip_busy()) return;                         // 리셋이 끝나기 전의 쓰기는 닿지 않는다
    if (reg == TxControlReg) s_txControl = val;
    else if (reg == TxASKReg) s_txAsk = val;
    else if (reg == TModeReg) s_tMode = val;
    else if (reg == TPrescalerReg) s_tPrescaler = val;
    else if (reg == TReloadRegH) s_tReloadH = val;
    else if (reg == TReloadRegL) s_tReloadL = val;
    else if (reg == ModeReg) s_mode = val;
    else if (reg == RFCfgReg) s_rfCfg = val;
}
byte MFRC522::PCD_ReadRegister(byte reg)
{
    SIM_SP();
    if (reg == VersionReg)
    {
        ++g_versionReads;
        if (!g_rc522RstHigh) return 0x00;
        if (s_versionSeqAt < s_versionSeqN) return s_versionSeq[s_versionSeqAt++];
        return g_versionReg;
    }
    // 죽은 버스는 어느 레지스터를 읽어도 그 값이다 — 0xFF 죽음이면 CommandReg 의 PowerDown 비트도 서 있어
    //  제품 pcdSoftReset 이 제한 시간(150ms)을 다 쓰고 나온다(19차 — 종전 가짜는 늘 0x00 이라 그 탈출을 아무도 안 탔다).
    if (reader_dead()) return dead_value();
    if (reg == TxControlReg) return g_cfgUnreadable ? 0x80 : s_txControl;
    if (reg == TxASKReg) return g_cfgUnreadable ? 0x00 : s_txAsk;
    if (reg == TModeReg) return g_cfgUnreadable ? 0x00 : s_tMode;
    if (reg == TPrescalerReg) return g_cfgUnreadable ? 0x00 : s_tPrescaler;
    if (reg == TReloadRegH) return g_cfgUnreadable ? 0x00 : s_tReloadH;
    if (reg == TReloadRegL) return g_cfgUnreadable ? 0x00 : s_tReloadL;
    if (reg == ModeReg) return g_cfgUnreadable ? 0x3F : s_mode;
    if (reg == RFCfgReg) return g_cfgUnreadable ? 0x48 : s_rfCfg;
    if (reg == CommandReg && s_softBusy) { --s_softBusy; return 0x10; }   // 소프트 리셋 중 — PowerDown 비트가 서 있다
    return 0x00;   // CommandReg: PowerDown 해제 = soft reset 완료
}
void MFRC522::PCD_AntennaOn()   // 실물 라이브러리와 같은 읽고-쓰기(lib/MFRC522/MFRC522.cpp PCD_AntennaOn)
{
    SIM_SP();
    const byte value = PCD_ReadRegister(TxControlReg);
    if ((value & 0x03) != 0x03) PCD_WriteRegister(TxControlReg, value | 0x03);
}
void MFRC522::PCD_StopCrypto1() { SIM_SP(); g_readerCrypto = false; }

// REQA/WUPA 는 같은 규칙 — WUPA 만 HALT 카드도 깨운다(ISO14443-3 6.3).
//  카드가 둘이면 둘 다 응답(충돌)이고 anticollision 이 한 장을 고른다. 못 고른 카드는 IDLE 로 돌아간다.
static MFRC522::StatusCode reqa_common(bool wupa, byte *atqa, byte *size)
{
    (void)card_away();
    if ((g_card == nullptr && g_cardB == nullptr) || g_powerCut || !antenna_on()) return MFRC522::STATUS_TIMEOUT;
    if (g_readerCrypto) { card_idle(); other_idle(); return MFRC522::STATUS_TIMEOUT; }
    const bool aOk = can_answer(g_card, g_cardState, wupa);
    const bool bOk = can_answer(g_cardB, g_cardStateB, wupa);
    if (!aOk && !bOk)
    {
        if (g_card && g_cardState != CARD_HALT) card_idle();
        other_idle();
        return MFRC522::STATUS_TIMEOUT;
    }
    if (!aOk && bOk) swap_cards();          // B 만 응답 → B 가 선택 대상
    g_cardState = CARD_READY;
    other_idle();
    if (atqa && size && *size >= 2) { atqa[0] = 0x04; atqa[1] = 0x00; *size = 2; }
    return (aOk && bOk) ? MFRC522::STATUS_COLLISION : MFRC522::STATUS_OK;
}
MFRC522::StatusCode MFRC522::PICC_RequestA(byte *atqa, byte *size) { SIM_SP(); return reqa_common(false, atqa, size); }
uint16_t g_wakeups;
MFRC522::StatusCode MFRC522::PICC_WakeupA(byte *atqa, byte *size) { SIM_SP(); ++g_wakeups; return reqa_common(true, atqa, size); }

bool MFRC522::PICC_ReadCardSerial()
{
    SIM_SP();
    if (g_card == nullptr || g_cardState != CARD_READY) return false;
    g_cardState = CARD_ACTIVE;
    uid.size = 4;
    memcpy(uid.uidByte, g_card->uid, 4);
    uid.sak = g_card->sak;
    return true;
}

MFRC522::StatusCode MFRC522::PICC_HaltA()
{
    SIM_SP();
    if (g_card == nullptr) return STATUS_OK;
    if (g_card->loseHalt) { g_card->loseHalt = false; return STATUS_OK; }
    if ((g_cardState == CARD_ACTIVE && !g_readerCrypto) || (g_cardState == CARD_AUTH && g_readerCrypto))
        g_cardState = CARD_HALT;
    else if (g_cardState == CARD_ACTIVE || g_cardState == CARD_AUTH)
        card_idle();
    return STATUS_OK;   // 실물도 무응답(타임아웃)을 성공으로 돌려준다
}

MFRC522::StatusCode MFRC522::PCD_Authenticate(byte cmd, byte block, MIFARE_Key *key, Uid *)
{
    SIM_SP();
    if (!card_op()) { g_readerCrypto = false; return STATUS_TIMEOUT; }
    SimCard &c = *g_card;
    ++c.authCount;
    const uint8_t sector = block / 4;
    bool ok = (g_cardState == CARD_ACTIVE && !g_readerCrypto) ||
              (g_cardState == CARD_AUTH && g_readerCrypto);   // nested 는 암호 상태로만
    if (ok)
    {
        if (cmd == PICC_CMD_MF_AUTH_KEY_B)
            ok = c.keyBAuth[sector] && memcmp(key->keyByte, c.keyB[sector], 6) == 0;
        else
            ok = memcmp(key->keyByte, c.keyA[sector], 6) == 0;
    }
    if (ok && c.failAuthAt && c.authCount == (uint16_t)c.failAuthAt) ok = false;
    if (!ok)
    {
        card_idle();
        g_readerCrypto = false;
        return STATUS_TIMEOUT;
    }
    g_cardState = CARD_AUTH;
    s_authSector = (int8_t)sector;
    s_authKeyB = (cmd == PICC_CMD_MF_AUTH_KEY_B);
    g_readerCrypto = true;
    return STATUS_OK;
}

static bool card_can_rw(byte block)
{
    return g_cardState == CARD_AUTH && g_readerCrypto && s_authSector == (int8_t)(block / 4);
}

MFRC522::StatusCode MFRC522::MIFARE_Read(byte block, byte *buffer, byte *size)
{
    SIM_SP();
    if (buffer == nullptr || *size < 18) return STATUS_NO_ROOM;
    if (!card_op()) return STATUS_TIMEOUT;
    SimCard &c = *g_card;
    ++c.readCount;
    if (!card_can_rw(block)) { card_idle(); return STATUS_TIMEOUT; }
    if (c.readErrBlock == (int16_t)block && c.readErrTimes)
    {
        if (c.readErrSkip) { --c.readErrSkip; }
        else
        {
            --c.readErrTimes;
            return STATUS_CRC_WRONG;   // 리더 쪽 수신 오류 — 카드는 그대로
        }
    }
    memcpy(buffer, c.data[block], 16);
    buffer[16] = buffer[17] = 0;
    *size = 18;
    return STATUS_OK;
}

MFRC522::StatusCode MFRC522::MIFARE_Write(byte block, byte *buffer, byte size)
{
    SIM_SP();
    if (buffer == nullptr || size < 16) return STATUS_INVALID;
    if (!card_op()) return STATUS_TIMEOUT;
    SimCard &c = *g_card;
    ++c.writeCount;
    if (!card_can_rw(block)) { card_idle(); return STATUS_TIMEOUT; }
    if (c.failWriteAt && c.writeCount >= (uint16_t)c.failWriteAt &&
        c.writeCount < (uint16_t)c.failWriteAt + (c.failWriteTimes ? c.failWriteTimes : 1))
    {
        card_idle();
        if (!c.leaveAtFail) return STATUS_MIFARE_NACK;
        card_remove();   // 접촉이 끊겼다 — 응답 없음
        return STATUS_TIMEOUT;
    }
    // MF1S50 표7: 접근조건 011(TraceQ) 트레일러는 KEY_B 인증에서만 쓸 수 있다 — KEY_A 면 NACK.
    if ((block & 3) == 3 && c.keyBAuth[block / 4] && !s_authKeyB) return STATUS_MIFARE_NACK;
    // 특정 블록만 NACK — 카드 상태는 유지(다음 블록 쓰기는 성공한다).
    if (c.nackBlock == (int16_t)block)
    {
        if (c.nackBlockSkip) { --c.nackBlockSkip; }
        else return STATUS_MIFARE_NACK;
    }
    memcpy(c.data[block], buffer, 16);
    if ((block & 3) == 3)
    {
        const uint8_t s = block / 4;
        memcpy(c.keyA[s], buffer, 6);
        memcpy(c.keyB[s], buffer + 10, 6);
        // 트레일러 C2 비트(byte8 bit3): g3=3(TraceQ) 이면 1 → KEY_B 인증 가능, g3=1(공장) 이면 0 → 불가
        c.keyBAuth[s] = (buffer[8] & 0x08) != 0;
    }
    return STATUS_OK;
}

// 실물과 같은 순수 함수(MFRC522.cpp 1.2.0 그대로)
MFRC522::PICC_Type MFRC522::PICC_GetType(byte sak)
{
    sak &= 0x7F;
    switch (sak)
    {
    case 0x04: return PICC_TYPE_NOT_COMPLETE;
    case 0x09: return PICC_TYPE_MIFARE_MINI;
    case 0x08: return PICC_TYPE_MIFARE_1K;
    case 0x18: return PICC_TYPE_MIFARE_4K;
    case 0x00: return PICC_TYPE_MIFARE_UL;
    case 0x10:
    case 0x11: return PICC_TYPE_MIFARE_PLUS;
    case 0x01: return PICC_TYPE_TNP3XXX;
    case 0x20: return PICC_TYPE_ISO_14443_4;
    case 0x40: return PICC_TYPE_ISO_18092;
    default:   return PICC_TYPE_UNKNOWN;
    }
}
void MFRC522::MIFARE_SetAccessBits(byte *b, byte g0, byte g1, byte g2, byte g3)
{
    SIM_SP();
    byte c1 = ((g3 & 4) << 1) | ((g2 & 4) << 0) | ((g1 & 4) >> 1) | ((g0 & 4) >> 2);
    byte c2 = ((g3 & 2) << 2) | ((g2 & 2) << 1) | ((g1 & 2) << 0) | ((g0 & 2) >> 1);
    byte c3 = ((g3 & 1) << 3) | ((g2 & 1) << 2) | ((g1 & 1) << 1) | ((g0 & 1) << 0);
    b[0] = (~c2 & 0xF) << 4 | (~c1 & 0xF);
    b[1] = c1 << 4 | (~c3 & 0xF);
    b[2] = c3 << 4 | c2;
}
