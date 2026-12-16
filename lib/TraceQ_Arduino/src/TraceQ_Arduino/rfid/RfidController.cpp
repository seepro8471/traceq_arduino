#include "TraceQ_Arduino/rfid/RfidController.hpp"

#include <string.h>

namespace
{
constexpr uint8_t kDefaultAccessKey[6] = {0x90, 0x25, 0x84, 0x71, 0x84, 0x72};
}

RfidController::RfidController()
    : mMfrc522(PIN_RFID, PIN_RESET)
{
    for (uint8_t i = 0; i < 6; ++i)
    {
        mAccessKey.keyByte[i]  = kDefaultAccessKey[i];
        mDefaultKey.keyByte[i] = 0xFF;
    }
}

void RfidController::Initialize()
{
    pinMode(PIN_RFID, OUTPUT);
    digitalWrite(PIN_RFID, HIGH);
    pinMode(PIN_RESET, OUTPUT);

    if (digitalRead(PIN_RESET) == LOW)
    {
        digitalWrite(PIN_RESET, HIGH);
        delay(50); // 하드 리셋 안정화. 데이터시트 권장.
    }
    else
    {
        pcdSoftReset();
    }

    // ★TModeReg 의 TAuto(0x80) — 송신 후 타이머 자동 시작. 이게 없으면
    //  TPrescaler/TReload 로 맞춰 둔 25ms 하드웨어 타임아웃이 절대 발화하지
    //  않아, 무응답(REQA 공회전·HaltA)마다 라이브러리의 소프트 카운터가 끝까지
    //  돌아 **288ms**를 태운다(실측). 1.0 은 같은 자리에 TxModeReg 를 써서
    //  (오탈자) 타이머가 꺼진 채 운영돼 왔다. TxModeReg 줄은 Poll 이 매번
    //  0x00 으로 덮어써 무의미하므로 그대로 두고, 한 번에 한 가지만 바꾼다.
    mMfrc522.PCD_WriteRegister(MFRC522::TModeReg, 0x80);
    mMfrc522.PCD_WriteRegister(MFRC522::TxModeReg, 0x80);
    mMfrc522.PCD_WriteRegister(MFRC522::TPrescalerReg, 0xA9);
    mMfrc522.PCD_WriteRegister(MFRC522::TReloadRegH, 0x03);
    mMfrc522.PCD_WriteRegister(MFRC522::TReloadRegL, 0xE8);
    mMfrc522.PCD_WriteRegister(MFRC522::TxASKReg, 0x40);
    mMfrc522.PCD_WriteRegister(MFRC522::ModeReg, 0x3D);
    // 수신 감도 최대 48dB(RxGain 111 · 아래 4비트는 리셋값 1000 그대로 · 리셋값 0x48 = 33dB) — 짧게 대는 태그를 멀리서도(2.2.42 사장님 12-16).
    mMfrc522.PCD_WriteRegister(MFRC522::RFCfgReg, 0x78);
    mMfrc522.PCD_AntennaOn();

    stopCrypto();
    dropAuthCache();
    mAuthUidSize = 0;
    mInitialized = true;
}

void RfidController::Reinitialize()
{
    EndSession();
    mInitialized = false;
    // [5차 판정 · 재론 금지] 태그가 3회 miss 로 Disconnected 된 **뒤에** 리더가 재초기화되면(안테나 OFF → 정지 풀림)
    //  같은 태그가 Connected 로 다시 잡힌다 — "뗐다 다시 댐" 과 물리적으로 구별할 수 없다(W1 ④). 창 안은 아래가 막는다.
    //  19차 사실: Disconnected 는 처리 뒤 무응답 3회(0.1초쯤)라 **태그를 아직 들고 있어도** 난다 — 그 뒤의 재초기화는 같은 접촉을
    //  또 처리한다(재시작 · `Sm!` 두 번 · Not W and D · 2초 넘게 들면 종료 기록). 그래서 호출자는 읽기 하나로 부르지 않는다(main loop).
    // ★present/prev/missCount 를 지우면 안 된다 — 칩 리셋은 안테나를 끄므로 올려 둔 카드가 전원을 잃고
    //  정지가 풀린다. 거기에 표시까지 지우면 같은 태그가 '새 태그' 가 되어, 재시작 창(2초)이 지난 태그면 세척·소독이
    //  곧바로 종료로 기록된다(더블터치 창 밖). EndSession 주석이 말하는 그 실기 확인 사례 그대로다.
    Initialize();
}

void RfidController::ReportVersionToSerial(uint8_t version)
{
    // 글자는 MFRC522::PCD_DumpVersionToSerial() 의 것 — 올눈·델파이는 ':' 로 갈라 앞 `Firmware Version` · 뒤 ` 0x0 = (unknown)` 을 보고,
    //  세척관리는 줄('\n') 단위로 0x0/0xFF 줄과 WARNING 줄을 본다. 올눈·델파이는 줄이 아니라 묵음 타이머 뒤의 덩이로 읽는다
    //  (그래서 호출자가 접촉 직후에는 이 줄을 내지 않는다 — main loop 의 kReaderQuietMs).
    if (!IsAliveVersion(version))
    {
        // 죽음은 값과 무관하게 `0x0` — 0xFF 로 내면 올눈·델파이가 음성을 못 낸다(정확 일치만 본다 · 18차).
        Serial.println(F("Firmware Version: 0x0 = (unknown)"));
        Serial.println(F("WARNING: Communication failure, is the MFRC522 properly connected?"));
        return;
    }
    Serial.print(F("Firmware Version: 0x"));
    Serial.print(version, HEX);
    switch (version)
    {
    case 0x88: Serial.println(F(" = (clone)")); break;
    case 0x90: Serial.println(F(" = v0.0")); break;
    case 0x91: Serial.println(F(" = v1.0")); break;
    case 0x92: Serial.println(F(" = v2.0")); break;
    default:   Serial.println(F(" = (unknown)")); break;
    }
}

void RfidController::pcdSoftReset()
{
    mMfrc522.PCD_WriteRegister(MFRC522::CommandReg, MFRC522::PCD_SoftReset);
    // 데이터시트 기준 soft reset 후 PowerDown 비트가 클리어될 때까지 대기.
    // 1.0은 delay(50)*3로 최대 150ms 고정. 2.0은 마이크로초 폴링으로 보통 수 ms 안에 종료.
    const unsigned long start = millis();   // 뺄셈형 — 49.7일 랩에서 대기가 0 이 되던 것
    while (millis() - start < TRACEQ_RFID_SOFTRESET_TIMEOUT_MS)
    {
        if ((mMfrc522.PCD_ReadRegister(MFRC522::CommandReg) & (1 << 4)) == 0)
        {
            return;
        }
        delayMicroseconds(200);
    }
    // 타임아웃 시에도 진행: 칩이 죽었으면 호출자(main loop)가 VersionReg 로 안다.
}

RfidController::TagStatus RfidController::Poll(bool wakeHalted)
{
    if (!mInitialized)
    {
        return TagStatus::NotYetConnected;
    }

    mTagPresentPrev = mTagPresent;

    byte bufferATQA[2];
    byte bufferSize{sizeof(bufferATQA)};

    // 1.0과 동일하게 RequestA 전 baudrate/ModWidth 복원 (이전 인증 후 변경된 상태 복구).
    mMfrc522.PCD_WriteRegister(MFRC522::TxModeReg, 0x00);
    mMfrc522.PCD_WriteRegister(MFRC522::RxModeReg, 0x00);
    mMfrc522.PCD_WriteRegister(MFRC522::ModWidthReg, 0x26);

    // WUPA 는 정지(HALT)된 카드도 깨운다 — 발급 대기에서만 쓴다(운영 루프가 쓰면 올려 둔 태그가 매번 다시 처리된다).
    mLastStatus = wakeHalted ? mMfrc522.PICC_WakeupA(bufferATQA, &bufferSize)
                             : mMfrc522.PICC_RequestA(bufferATQA, &bufferSize);
    const bool present =
        (mLastStatus == MFRC522::STATUS_OK || mLastStatus == MFRC522::STATUS_COLLISION) &&
        mMfrc522.PICC_ReadCardSerial();

    mTagPresent = present;

    // 정지(HALT) 못 시킨 카드는 REQA 에 한 번 걸러 응답한다(ACTIVE→IDLE) — 3회 연속 무응답만 이탈로 본다.
    // (1회로 보면 인증 실패·HaltA 유실 뒤 올려 둔 태그가 3루프마다 다시 처리된다.)
    if (!present && mTagPresentPrev && ++mMissCount < 3)
    {
        mTagPresent = true;
        return TagStatus::KeepAlive;
    }
    mMissCount = 0;

    if (!present)
    {
        // 태그가 사라진 시점이면 세션 종료 — 리더 암호화 상태까지 정리해야
        // 다음 태그의 REQA 가 성립한다.
        if (mTagPresentPrev)
        {
            stopCrypto();
            dropAuthCache();
            mAuthUidSize = 0;
            return TagStatus::Disconnected;
        }
        return TagStatus::NotYetConnected;
    }

    const auto pt = MFRC522::PICC_GetType(mMfrc522.uid.sak);
    if (pt != MFRC522::PICC_TYPE_MIFARE_1K && pt != MFRC522::PICC_TYPE_MIFARE_4K)
    {
        // 지원 안 하는 카드도 반드시 정지시킨다 — 안 그러면 두 폴링마다 응답해 present 가 참으로 굳고,
        // 그 위에 올린 스코프 태그가 KeepAlive 로 먹혀 화면·소리·전송이 전부 무음이 된다(교통·출입카드).
        mMfrc522.PICC_HaltA();
        // ★Invalid 는 세션이 아니다 — 표시를 남기면 출입카드와 스코프가 **같이** 있을 때 스코프의 첫
        //  Poll 이 prev=참으로 KeepAlive 가 되어 카드를 치울 때까지 무음(5차 B).
        mTagPresent = false;
        mTagPresentPrev = false;
        mMissCount = 0;
        return TagStatus::Invalid;
    }

    // UID 가 이전 인증과 다르면 리더 암호·인증 캐시를 정리한다(반환은 아래 prev+lastUid 판정 — 제품 경로에서 sameUid 는
    // 사실상 늘 거짓, EndSession 이 매 처리 뒤 mAuthUidSize 를 0 으로 두기 때문. 5차 B 계수 1,500회 중 참 0).
    bool sameUid = (mAuthUidSize != 0) &&
                   (mAuthUidSize == mMfrc522.uid.size) &&
                   (memcmp(mAuthUid, mMfrc522.uid.uidByte, mAuthUidSize) == 0);
    if (!sameUid)
    {
        stopCrypto();
        dropAuthCache();
    }

    // ★"같은 태그는 한 접촉에 1회만" 판정을 prev 만으로 하지 않는다 — 처리 뒤 알림음(최대 2.6초) 동안 **다른** 태그를 대면
    //  prev=참이라 KeepAlive 로 먹혀 무음이었다(5차 V2 · 사장님 09-26 "처리되게"). 같은 UID 가 계속 있으면 KeepAlive,
    //  다른 UID 면 Connected. 같은 태그를 뗐다 다시 대면 prev=거짓이라 Connected(종전과 같다).
    // [5차 판정 · 재론 금지] 태그 **둘을 겹쳐** 올리고 HaltA 가 유실되면(두 조건 동시) 앞 태그가 뒤 태그 다음에 다시 잡혀
    //  재처리된다(X2). 2칸 이력은 상태 증가라 두지 않는다 — **겹쳐 올림은 현장에 없다**(사장님 확인 09-27:
    //  태그를 올려 두지 않고 접촉하고 바로 뗀다 → 두 태그를 겹쳐 쥐고 대는 일이 없다 · 현장 목록에서 닫음).
    const bool sameAsLast = (mLastUidSize != 0) && (mLastUidSize == mMfrc522.uid.size) &&
                            (memcmp(mLastUid, mMfrc522.uid.uidByte, mLastUidSize) == 0);
    if (mTagPresentPrev && sameAsLast) return TagStatus::KeepAlive;

    mLastUidSize = mMfrc522.uid.size > sizeof(mLastUid) ? sizeof(mLastUid) : mMfrc522.uid.size;
    memcpy(mLastUid, mMfrc522.uid.uidByte, mLastUidSize);
    mLost = false;
    return TagStatus::Connected;
}

// 카드 쪽 오류(무응답·인증 실패·쓰기 거절) 뒤 카드는 대기로 돌아가 같은 세션으로는 다시 말이 안 된다 — 같은 태그를 다시 골라 되살린다.
//  태그가 떠났거나 다른 태그면 거짓 · 이 세션의 남은 동작은 곧바로 실패한다(떠난 태그에 동작마다 기다리지 않게).
bool RfidController::reselect()
{
    if (mLastUidSize == 0) return false;   // 부르는 쪽(Read·authenticate)이 mLost 를 먼저 본다
    if (wakeSame()) return true;
    mLost = true;
    return false;
}

// 이 세션의 태그(UID)를 WUPA 로 깨워 다시 선택한다(정지·대기 모두) — 다른 태그면 손대지 않고 거짓.
bool RfidController::wakeSame()
{
    stopCrypto();
    dropAuthCache();
    mMfrc522.PCD_WriteRegister(MFRC522::TxModeReg, 0x00);
    mMfrc522.PCD_WriteRegister(MFRC522::RxModeReg, 0x00);
    mMfrc522.PCD_WriteRegister(MFRC522::ModWidthReg, 0x26);
    // 인증 상태로 남은 카드는 평문 WUPA 를 오류로 받고 대기로만 간다 — 둘째 WUPA 가 깨운다.
    for (uint8_t i = 0; i < 2; ++i)
    {
        byte atqa[2];
        byte n = sizeof(atqa);
        const auto st = mMfrc522.PICC_WakeupA(atqa, &n);
        if (st != MFRC522::STATUS_OK && st != MFRC522::STATUS_COLLISION) continue;
        if (!mMfrc522.PICC_ReadCardSerial()) break;
        if (mMfrc522.uid.size == mLastUidSize && memcmp(mMfrc522.uid.uidByte, mLastUid, mLastUidSize) == 0) return true;
        // 다른 태그 — 손대지 않고 대기로 돌린다(선택된 카드는 다음 REQA 를 오류로 받고 대기로 간다 · Poll 주석과 같은 실기 동작).
        //  재우면(HaltA) 종전과 달리 그 태그가 뗐다 댈 때까지 안 읽힌다 — 종전처럼 다음 Poll 이 따로 처리하게 둔다.
        n = sizeof(atqa);
        (void)mMfrc522.PICC_RequestA(atqa, &n);
        break;
    }
    return false;
}

// 이 접촉이 끝내 실패했다 — **실패음 전에** 태그를 다시 선택해 둔다. 오류 뒤 대기로 남은 카드는 HaltA 를 못 들어, 들고 있으면
//  다음 Poll 이 다시 처리했다. 선택해 두면 들고 있을 때 EndSession 의 HaltA 가 재우고(올려 둔 태그는 한 번만), 실패음을 듣고
//  뗐다 다시 댄 태그는 전원을 새로 받아 대기라 HaltA 를 안 듣고 다음 Poll 이 새 접촉으로 잡는다(EndSession(true) 가 UID 를 잊는다).
void RfidController::park()
{
    mSessionFailed = true;
    if (mLost || mLastUidSize == 0) return;   // 이미 떠났다 — 깨울 것이 없다(기다리지 않는다)
    (void)wakeSame();
}

bool RfidController::authenticate(uint8_t block)
{
    if (mLost) return false;
    return ensureAuthenticated(block) || (reselect() && ensureAuthenticated(block));
}

void RfidController::dropAuthCache()
{
    // 세션 내부 복구 — StopCrypto1 금지 (카드는 암호화 상태를 유지하므로
    // 리더만 평문이 되면 이후 nested authentication 이 전부 실패한다).
    mAuthValid = false;
    mAuthSector = 0xFF;
}

void RfidController::stopCrypto()
{
    // 세션 경계 — 무조건 해제. 리더가 암호화 상태로 굳으면 이후 REQA(Poll)
    // 가 전부 실패해 "리더가 죽은 것처럼" 보인다. 불필요한 호출은 무해하다.
    mMfrc522.PCD_StopCrypto1();
    mCryptoOn = false;
}

void RfidController::EndSession(bool forgetFailed)
{
    // 순서 고정: HaltA(카드 세션 종료) → StopCrypto1(리더 평문화).
    mMfrc522.PICC_HaltA();
    stopCrypto();
    dropAuthCache();
    mAuthUidSize = 0;
    // 실패한 접촉이면 그 UID 를 잊는다 — 실패음 중·직후에 다시 댄 같은 태그가 '같은 접촉(KeepAlive)' 으로 먹혀
    //  세 번째에야 되던 것(사장님 12-16 "두 번 세 번씩" · 2.2.42). 들고 있는 태그는 park 가 재워 둬 다시 처리되지 않는다.
    if (forgetFailed && mSessionFailed) mLastUidSize = 0;
    mSessionFailed = false;
    // 주의: mTagPresent는 지우지 않는다. 지우면 태그를 계속 대고 있을 때
    // 다음 Poll이 또 Connected를 반환해 같은 태그가 반복 처리된다(실기 확인).
    // 1.0은 present/prev 플래그를 유지해 "올려둔 태그는 1회만 처리"였다 —
    // 플래그를 유지하면 유지 중엔 KeepAlive, 뗐다 다시 대면 Connected가 된다.
}

void RfidController::SetAccessKey(const uint8_t key[6])
{
    for (uint8_t i = 0; i < 6; ++i)
    {
        mAccessKey.keyByte[i] = key[i];
    }
    // 키가 바뀌면 진행 중인 세션도 의미가 없다 — 캐시·암호 상태 모두 정리.
    stopCrypto();
    dropAuthCache();
}

bool RfidController::ensureAuthenticated(uint8_t block)
{
    const uint8_t sector = SectorOfBlock(block);

    // 캐시 hit: UID 동일 + 섹터 동일 → 재인증 skip (성능 핵심).
    if (mAuthValid && mAuthSector == sector &&
        mAuthUidSize == mMfrc522.uid.size &&
        memcmp(mAuthUid, mMfrc522.uid.uidByte, mAuthUidSize) == 0)
    {
        return true;
    }

    // 다른 섹터로 이동: StopCrypto1 없이 그대로 재인증(nested authentication).
    // 카드는 인증 후 암호화 상태를 유지하므로, 리더만 StopCrypto1로 평문이 되면
    // 카드가 암호화된 인증 명령을 기대해 두 번째 섹터부터 전부 AuthFailed 가 된다
    // (실기 확인: 섹터0 성공 → 섹터1 인증 실패). 1.0도, MFRC522 라이브러리의
    // 덤프 예제도 중간 StopCrypto1 없이 섹터를 연속 인증한다.
    dropAuthCache();

    // 트레일러 블록 주소로 인증해야 섹터 전체에 대한 권한 부여.
    const uint8_t trailer = TrailerOfSector(sector);
    mLastStatus = mMfrc522.PCD_Authenticate(
        MFRC522::PICC_CMD_MF_AUTH_KEY_B, trailer, &mAccessKey, &mMfrc522.uid);

    if (mLastStatus != MFRC522::STATUS_OK)
    {
        // 인증 실패 = 세션이 깨진 것 — 리더를 평문으로 되돌려야 다음 Poll(REQA)이 산다.
        stopCrypto();
        return false;
    }

    mCryptoOn  = true;
    mAuthValid = true;
    mAuthSector = sector;
    mAuthUidSize = mMfrc522.uid.size;
    memcpy(mAuthUid, mMfrc522.uid.uidByte, mAuthUidSize);
    return true;
}

// [5차 판정 · 재론 금지] `mInitialized` 관문은 방어(Initialize 는 setup 에서 항상) · `VerifyMismatch` 는 확인 읽기 실패도 같은 이름
//  (소비처는 !=Ok 만 봄) · `WriteTrailer/SetAccessKey/LastStatus/Uid` 는 호출자 0 이지만 둔다(리팩터 금지).
RfidResult RfidController::Read(uint8_t block, void *out, uint8_t outSize)
{
    if (!mInitialized) return RfidResult::NotInitialized;
    if (out == nullptr || outSize == 0 || outSize > MIFARE_BLOCK_SIZE)
        return RfidResult::InvalidArgument;

    if (mLost) return RfidResult::AuthFailed;

    uint8_t buf[MIFARE_READ_BUFFER_SIZE]{};
    RfidResult r = readOnce(block, buf);
    if (r == RfidResult::ReadFailed)
    {
        // 리더 쪽 수신 오류면 카드는 그대로 — 캐시만 버리고 nested 재인증 후 1회 재시도.
        // (StopCrypto1 을 하면 카드와 어긋나 이후 블록이 전부 실패한다.
        //  서버 덤프처럼 수십 블록을 연속으로 읽는 경로에서 1회 실패가
        //  나머지 전부를 0 으로 오염시키던 문제 — 2.2.5 수정)
        dropAuthCache();
        r = readOnce(block, buf);
    }
    if (r != RfidResult::Ok && reselect()) r = readOnce(block, buf);   // 카드 쪽 오류 — 같은 태그를 다시 골라 한 번 더(2.2.42)
    if (r != RfidResult::Ok)
    {
        park();
        return r;
    }

    memcpy(out, buf, outSize);
    return RfidResult::Ok;
}

RfidResult RfidController::readOnce(uint8_t block, uint8_t buf[MIFARE_READ_BUFFER_SIZE])
{
    if (!ensureAuthenticated(block)) return RfidResult::AuthFailed;
    byte size = MIFARE_READ_BUFFER_SIZE;
    mLastStatus = mMfrc522.MIFARE_Read(block, buf, &size);
    return mLastStatus == MFRC522::STATUS_OK ? RfidResult::Ok : RfidResult::ReadFailed;
}

RfidResult RfidController::writeOnce(uint8_t block, const uint8_t buffer[16])
{
    mLastStatus = mMfrc522.MIFARE_Write(block, const_cast<uint8_t *>(buffer), MIFARE_BLOCK_SIZE);
    return (mLastStatus == MFRC522::STATUS_OK) ? RfidResult::Ok : RfidResult::WriteFailed;
}

bool RfidController::verifyBlock(uint8_t block, const uint8_t expected[16])
{
    uint8_t buf[MIFARE_READ_BUFFER_SIZE]{};
    byte size = sizeof(buf);
    mLastStatus = mMfrc522.MIFARE_Read(block, buf, &size);
    if (mLastStatus != MFRC522::STATUS_OK) return false;
    return memcmp(buf, expected, MIFARE_BLOCK_SIZE) == 0;
}

RfidResult RfidController::Write(uint8_t block, const void *value, uint8_t size)
{
    if (!mInitialized) return RfidResult::NotInitialized;
    if (value == nullptr || size == 0 || size > MIFARE_BLOCK_SIZE)
        return RfidResult::InvalidArgument;
    if (IsManufacturerBlock(block) || IsSectorTrailer(block))
        return RfidResult::ProtectedBlock;

    uint8_t buffer[MIFARE_BLOCK_SIZE]{};
    memcpy(buffer, value, size); // size<16이면 zero-pad.

    return writeVerified(block, buffer);
}

// ★쓰기 재시도·검증의 **정본 하나** — Write() 와 WriteBlocks() 가 같이 쓴다. 종전엔 두 벌이었고
//  WriteBlocks 쪽(검사명 3블록·환자 소거 2블록)은 어느 시험도 안 잠가, 검증이 죽어도 초록이었다.
RfidResult RfidController::writeVerified(uint8_t block, const uint8_t buffer[16])
{
    const RfidResult r = writeRetries(block, buffer);
    if (r != RfidResult::Ok) park();
    return r;
}

RfidResult RfidController::writeRetries(uint8_t block, const uint8_t buffer[16])
{
    if (!authenticate(block)) return RfidResult::AuthFailed;

    RfidResult lastError = RfidResult::WriteFailed;
    for (uint8_t attempt = 0; attempt < TRACEQ_RFID_MAX_WRITE_RETRIES; ++attempt)
    {
        if (writeOnce(block, buffer) == RfidResult::Ok)
        {
#if TRACEQ_RFID_VERIFY_WRITES
            if (verifyBlock(block, buffer)) return RfidResult::Ok;
            // verify 실패 → 재시도. 캐시만 무효화하고 nested 재인증
            // (StopCrypto1을 하면 카드의 암호화 상태와 어긋나 재인증이 실패한다).
            lastError = RfidResult::VerifyMismatch;
#else
            return RfidResult::Ok;
#endif
        }
        else
        {
            lastError = RfidResult::WriteFailed;   // 쓰기 자체 실패 → nested 재인증 후 재시도.
        }
        if (attempt + 1 == TRACEQ_RFID_MAX_WRITE_RETRIES) break;   // 마지막 실패 뒤 재인증은 낭비 + 진짜 원인을 AuthFailed 로 가린다
        dropAuthCache();
        if (!authenticate(block)) return RfidResult::AuthFailed;   // nested 가 안 되면(쓰기 거절 뒤 카드 대기) 다시 골라서
    }
    return lastError;
}

RfidResult RfidController::WriteBlocks(uint8_t startBlock, uint8_t count,
                                       const void *values, uint8_t stride)
{
    if (!mInitialized) return RfidResult::NotInitialized;
    if (values == nullptr || count == 0 || stride == 0 || stride > MIFARE_BLOCK_SIZE)
        return RfidResult::InvalidArgument;

    const uint8_t *src = static_cast<const uint8_t *>(values);
    uint8_t buffer[MIFARE_BLOCK_SIZE];

    for (uint8_t i = 0; i < count; ++i)
    {
        const uint8_t block = startBlock + i;

        if (IsManufacturerBlock(block) || IsSectorTrailer(block))
        {
            // 트레일러는 자동 skip(입력 버퍼도 한 칸 소비한다 — 호출자가 그 자리에 빈 조각을 둬야 한다)
            // — 호출자가 startBlock~count 범위에 트레일러를
            // 포함시키더라도 안전하게 다음 블록으로 진행.
            src += stride;
            continue;
        }

        memset(buffer, 0, MIFARE_BLOCK_SIZE);
        memcpy(buffer, src, stride);
        src += stride;

        // 섹터 캐시 덕에 같은 섹터는 인증 1회 — 재시도·검증은 Write() 와 같은 정본.
        const RfidResult r = writeVerified(block, buffer);
        if (r != RfidResult::Ok) return r;
    }
    return RfidResult::Ok;
}

RfidResult RfidController::Clear(uint8_t block)
{
    if (IsManufacturerBlock(block) || IsSectorTrailer(block))
        return RfidResult::ProtectedBlock;
    uint8_t zero[MIFARE_BLOCK_SIZE]{};
    return Write(block, zero, MIFARE_BLOCK_SIZE);
}

RfidResult RfidController::ClearSector(uint8_t sector)
{
    if (!mInitialized) return RfidResult::NotInitialized;
    if (sector >= MIFARE_1K_SECTOR_COUNT) return RfidResult::InvalidArgument;   // 16 이상은 앞 섹터를 가리켰다
    const uint8_t trailer = TrailerOfSector(sector);
    const uint8_t firstData = (sector == 0)
        ? 1                                      // 섹터0: 제조사 블록 0 회피.
        : static_cast<uint8_t>(sector * MIFARE_BLOCKS_PER_SECTOR);
    uint8_t zero[MIFARE_BLOCK_SIZE]{};

    for (uint8_t blk = firstData; blk < trailer; ++blk)
    {
        RfidResult r = Write(blk, zero, MIFARE_BLOCK_SIZE);
        if (r != RfidResult::Ok) return r;
    }
    return RfidResult::Ok;
}

RfidResult RfidController::ClearTag()
{
    for (uint8_t s = 0; s < MIFARE_1K_SECTOR_COUNT; ++s)
    {
        RfidResult r = ClearSector(s);
        if (r != RfidResult::Ok) return r;
    }
    return RfidResult::Ok;
}

RfidResult RfidController::WriteTrailer(uint8_t trailerBlock, const uint8_t trailerData[16])
{
    if (!mInitialized) return RfidResult::NotInitialized;
    if (trailerData == nullptr) return RfidResult::InvalidArgument;
    if (!IsSectorTrailer(trailerBlock)) return RfidResult::InvalidArgument;

    if (!ensureAuthenticated(trailerBlock)) return RfidResult::AuthFailed;

    mLastStatus = mMfrc522.MIFARE_Write(
        trailerBlock, const_cast<uint8_t *>(trailerData), MIFARE_BLOCK_SIZE);

    if (mLastStatus != MFRC522::STATUS_OK) return RfidResult::WriteFailed;
    // 트레일러 변경 후에는 키가 바뀌었을 수 있으므로 캐시 무효.
    // (세션은 유지 — 다음 접근은 새 키로 nested 재인증한다.)
    dropAuthCache();
    return RfidResult::Ok;
}

RfidResult RfidController::InstallTraceQKeys()
{
    if (!mInitialized) return RfidResult::NotInitialized;

    // 1.0 `RfidScanner::SetAccessMethod`와 동일한 트레일러 레이아웃:
    // [KEY_A=FF×6 유지][AccessBits g0~g3=3][GPB][KEY_B=AccessKey]
    uint8_t trailerBuffer[MIFARE_BLOCK_SIZE] = {
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, // KEY_A는 공장 기본 유지
        0, 0, 0,
        0,
        0, 0, 0, 0, 0, 0,
    };
    memcpy(&trailerBuffer[10], mAccessKey.keyByte, 6);
    mMfrc522.MIFARE_SetAccessBits(&trailerBuffer[6], 3, 3, 3, 3);

    // 1.0(SetAccessMethod)과 동일하게 StopCrypto1 없이 섹터를 연속 인증한다.
    // ★중간이나 끝에서 StopCrypto1 을 하면 카드는 인증 상태로 남고 리더만
    //  평문이 되어 직후 ClearTag()/Company 기록이 전부 AuthFailed 가 된다.
    //  정리는 호출측의 EndSession(HaltA→StopCrypto1)이 담당한다.
    dropAuthCache();

    for (uint8_t sector = 0; sector < MIFARE_1K_SECTOR_COUNT; ++sector)
    {
        const uint8_t trailer = TrailerOfSector(sector);
        mLastStatus = mMfrc522.PCD_Authenticate(
            MFRC522::PICC_CMD_MF_AUTH_KEY_A, trailer, &mDefaultKey, &mMfrc522.uid);
        if (mLastStatus != MFRC522::STATUS_OK) return RfidResult::AuthFailed;
        mCryptoOn = true;

        // ★멱등 — 발급 도중 전원이 나가 반만 바뀐 태그는 접근조건(011)이 이미 TraceQ 라 KEY_A 로는
        //  트레일러를 다시 쓸 수 없다(MF1S50 표7 → NACK). 이미 그 접근비트면 건너뛰어 재시도가 통과하게.
        uint8_t cur[MIFARE_READ_BUFFER_SIZE]{};
        byte curSize = sizeof(cur);
        if (mMfrc522.MIFARE_Read(trailer, cur, &curSize) == MFRC522::STATUS_OK &&
            memcmp(&cur[6], &trailerBuffer[6], 3) == 0)
            continue;

        mLastStatus = mMfrc522.MIFARE_Write(trailer, trailerBuffer, MIFARE_BLOCK_SIZE);
        if (mLastStatus != MFRC522::STATUS_OK) return RfidResult::WriteFailed;
    }
    // 키가 바뀌었으므로 캐시만 버린다 (세션·암호화 상태는 유지).
    dropAuthCache();
    return RfidResult::Ok;
}

RfidResult RfidController::RestoreFactoryKeys()
{
    if (!mInitialized) return RfidResult::NotInitialized;

    // 1.0 `RfidScanner::InitAccessMethod`와 동일한 공장 기본 트레일러:
    // [KEY_A=FF×6][AccessBits (0,0,0,1)][GPB][KEY_B=FF×6]
    uint8_t trailerBuffer[MIFARE_BLOCK_SIZE] = {
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0, 0, 0,
        0,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    };
    mMfrc522.MIFARE_SetAccessBits(&trailerBuffer[6], 0, 0, 0, 1);

    // 1.0(InitAccessMethod)과 동일 — 중간 StopCrypto1 금지 (위 Install 주석 참조).
    // 전 섹터가 TraceQ 키(KEY_B)라는 전제 — 도중에 끊긴 태그는 type 0 뒤 type 2 로 회복한다(SerialProcessor::NewTag 의 18차 판정).
    dropAuthCache();

    for (uint8_t sector = 0; sector < MIFARE_1K_SECTOR_COUNT; ++sector)
    {
        const uint8_t trailer = TrailerOfSector(sector);
        mLastStatus = mMfrc522.PCD_Authenticate(
            MFRC522::PICC_CMD_MF_AUTH_KEY_B, trailer, &mAccessKey, &mMfrc522.uid);
        if (mLastStatus != MFRC522::STATUS_OK) return RfidResult::AuthFailed;
        mCryptoOn = true;

        mLastStatus = mMfrc522.MIFARE_Write(trailer, trailerBuffer, MIFARE_BLOCK_SIZE);
        if (mLastStatus != MFRC522::STATUS_OK) return RfidResult::WriteFailed;
    }
    dropAuthCache();
    return RfidResult::Ok;
}
