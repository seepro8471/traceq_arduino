#pragma once

#include <Arduino.h>
#include <MFRC522.h>

#include "TraceQ_Arduino/data/PinMap.hpp"
#include "TraceQ_Arduino/data/BlockMap.hpp"
#include "TraceQ_Arduino/rfid/RfidConfig.hpp"

/**
 * \class RfidController
 * \brief TraceQ Arduino 2.0의 RFID 제어 클래스.
 *
 * 1.0 (`RC522Controller` + `RfidScanner`)을 다음과 같이 재설계:
 *
 *  1) 섹터-캐싱 인증
 *     동일 섹터 내 여러 블록을 연속 쓸 때 인증을 1회만 수행한다.
 *     `WriteBlocks()`는 같은 섹터에서 인증 1회 → N블록 쓰기로 동작.
 *     1.0은 블록마다 매번 PCD_Authenticate를 호출해 7블록 쓰기에 7회 인증이 발생.
 *
 *  2) 안전한 종료
 *     `EndSession()` 단일 진입점에서 PICC_HaltA → PCD_StopCrypto1 보장.
 *     Read/Write 재시도 안에서는 캐시를 무효화한다. 끝내 실패하면 `park()` 가 태그를 다시 선택해 둔다(캐시도 버린다 · 2.2.42).
 *
 *  3) 트레일러/제조사 블록 보호
 *     `Write/Clear` 진입 시 IsSectorTrailer/IsManufacturerBlock 검사.
 *     트레일러는 InstallTraceQKeys/RestoreFactoryKeys 가 바꾼다(WriteTrailer 는 호출자 0).
 *
 *  4) 쓰기 검증 + 재시도
 *     TRACEQ_RFID_VERIFY_WRITES=1 이면 쓰기 후 같은 블록을 read-back 비교.
 *     TRACEQ_RFID_MAX_WRITE_RETRIES 는 **총 시도 횟수**(3 = 재시도 2). 읽기는 총 2회.
 *
 *  5) 태그 발급 키 전환
 *     InstallTraceQKeys/RestoreFactoryKeys(공장 FF 키 ↔ TraceQ KEY_B) — Install 은 1.0 SetAccessMethod 와
 *     같은 트레일러를 쓰되 이미 바뀐 섹터는 건너뛴다(멱등) · Restore 는 1.0 InitAccessMethod 와 동일.
 *     (SPI 속도는 벤더 사본의 `MFRC522_SPICLOCK`(platformio.ini)로 정한다.)
 *
 *  6) 초기화 대기
 *     pcd_reset 은 millis() 기반으로 최대 150ms 를 **막고** 기다린다(비-블로킹이 아니다).
 *
 *  7) 1K/4K 자동 감지
 *     PICC_TYPE_MIFARE_1K 와 _4K 모두 허용.
 */
class RfidController
{
public:
    enum class TagStatus : uint8_t
    {
        NotYetConnected,
        Connected,    // 새 태그 진입
        KeepAlive,    // 동일 태그 유지
        Disconnected, // 태그 이탈
        Invalid,      // UID 못 읽거나 지원 안 함
    };

    RfidController();

    /// 부팅 때 한 번 + Reinitialize 가 부른다. (1.0은 loop마다 호출했지만 불필요.)
    void Initialize();

    /// VersionReg 를 **한 번** 읽는다 — 살아있음 판정·화면·PC 알림이 이 한 값을 같이 쓴다. 따로 읽으면 콘넥터가 떨릴 때 보낸 줄과
    /// 기록한 상태가 어긋난 채 굳었다(18차 · 다섯 갈래 독립 발견).
    uint8_t ReadVersion() { return mMfrc522.PCD_ReadRegister(MFRC522::VersionReg); }
    /// 0x00·0xFF = SPI 가 죽었다(모듈 빠짐·전원 없음).
    static bool IsAliveVersion(uint8_t version) { return version != 0x00 && version != 0xFF; }
    /// 칩 설정이 Initialize 가 쓴 그대로인가 — 그 함수가 쓰는 레지스터 여덟을 되읽는다(TxModeReg 는 Poll 이 매 loop 덮으므로 뺀다 ·
    /// ModeReg 는 정의된 비트만). 모듈 전원이 나갔다 오면 전부 리셋값이고, 콘넥터 순단으로 그 중 하나만 빠져도 태그를 못 읽는다.
    /// 살아 있는데 이것이 거짓이면 호출자가 다시 초기화한다(18차 안테나 비트 · 19차 전부 — 끝자락만 닿은 초기화를 못 봤다).
    bool IsConfigured()
    {
        return mMfrc522.PCD_ReadRegister(MFRC522::TModeReg) == 0x80 &&
               mMfrc522.PCD_ReadRegister(MFRC522::TPrescalerReg) == 0xA9 &&
               mMfrc522.PCD_ReadRegister(MFRC522::TReloadRegH) == 0x03 &&
               mMfrc522.PCD_ReadRegister(MFRC522::TReloadRegL) == 0xE8 &&
               (mMfrc522.PCD_ReadRegister(MFRC522::TxASKReg) & 0x40) != 0 &&
               (mMfrc522.PCD_ReadRegister(MFRC522::ModeReg) & 0xAB) == 0x29 &&
               (mMfrc522.PCD_ReadRegister(MFRC522::RFCfgReg) & 0x70) == 0x70 &&
               (mMfrc522.PCD_ReadRegister(MFRC522::TxControlReg) & 0x03) == 0x03;
    }

    /// 칩을 다시 초기화한다. 호출자(main loop): 죽음이 이어지는 동안 · 확인된 죽음 뒤 살아난 첫 loop · 설정이 날아가 보이는 것이 이어질 때.
    /// 죽은 칩은 쓰기를 못 들으므로 죽은 동안의 호출만으로는 복구되지 않는다(2.0~2.2.35 는 그것만 했다).
    void Reinitialize();

    /// 새 태그 감지 (1.0의 IsNewTagPresent + IsTagPresent 통합).
    /// wakeHalted=true 면 WUPA 로 정지(HALT)된 카드도 깨운다 — 발급 대기 전용.
    TagStatus Poll(bool wakeHalted = false);

    /// 올려 둔 카드도 다음 Poll 에서 새 카드(Connected)로 보게 한다 — 발급 명령이 "먼저 올려 둔 태그"를 잡도록.
    /// (운영 루프가 이미 처리해 정지시킨 TraceQ 태그는 Poll(true) 로 깨워야 잡힌다.)
    void ForgetTag() { mTagPresent = false; mTagPresentPrev = false; mMissCount = 0; }

    /// 현재 캐시된 UID (Poll() 후 Connected/KeepAlive일 때만 유효).
    const MFRC522::Uid &Uid() const { return mMfrc522.uid; }

    /// 단일 블록 읽기. 같은 섹터면 인증 캐시 재사용. 카드 쪽 오류면 같은 태그를 다시 골라 한 번 더(쓰기도 같다).
    RfidResult Read(uint8_t block, void *out, uint8_t outSize);

    /// 다시 고르기에 실패한 세션에 한 번 더 기회를 준다 — 접촉 첫 읽기의 재시도 전용(main · 가장자리에서 잡힌 태그).
    void RetryLost() { mLost = false; }

    /// 단일 블록 쓰기. 검증/재시도 포함. 트레일러/제조사 블록 거부.
    RfidResult Write(uint8_t block, const void *value, uint8_t size);

    /**
     * 연속 블록 일괄 쓰기 — 핵심 성능 최적화 경로.
     *
     * `values`는 길이 `count * stride` 바이트의 연속 버퍼.
     * 각 블록 페이로드는 16바이트 (stride 권장 16). stride < 16이면 zero-pad.
     * 같은 섹터 내 블록은 인증 1회로 처리.
     * 중간에 트레일러 블록을 만나면 자동 skip.
     */
    RfidResult WriteBlocks(uint8_t startBlock, uint8_t count,
                           const void *values, uint8_t stride = MIFARE_BLOCK_SIZE);

    /// 블록을 0으로 초기화.
    RfidResult Clear(uint8_t block);

    /// 섹터 전체(데이터 블록만) 0으로 초기화. 트레일러/제조사 블록은 자동 회피.
    RfidResult ClearSector(uint8_t sector);

    /// 전체 태그(섹터 0~15, 트레일러 제외) 0으로 초기화.
    RfidResult ClearTag();

    /**
     * 트레일러 블록 명시적 쓰기. 잘못된 AccessBits는 태그를 영구 잠글 수 있으므로
     * 이 호출은 신중히. 1.0의 SetAccessMethod/InitAccessMethod 대체용.
     */
    RfidResult WriteTrailer(uint8_t trailerBlock, const uint8_t trailerData[16]);

    /**
     * 공장 태그(KEY_A/B = FF×6) → TraceQ 태그: 섹터(0~15) 트레일러에
     * [KEY_A=FF 유지, AccessBits g0~g3=3, KEY_B=AccessKey]를 기록. **이미 바뀐 섹터는 건너뛴다**(멱등 —
     * 1.0 `RfidScanner::SetAccessMethod` 는 전 섹터를 무조건 썼다). KEY_A(FF)로 인증.
     * cfg_new_tag type_id 0 경로에서 사용.
     */
    RfidResult InstallTraceQKeys();

    /**
     * TraceQ 태그 → 공장 기본: 전 섹터 트레일러에
     * [KEY_A=FF, AccessBits (0,0,0,1), KEY_B=FF]를 복원.
     * 1.0 `RfidScanner::InitAccessMethod`와 동일 절차 (KEY_B(AccessKey)로 인증).
     * cfg_new_tag type_id 2 경로에서 사용.
     */
    RfidResult RestoreFactoryKeys();

    /// 현재 태그 세션 종료. HaltA + StopCrypto1 + 캐시 무효화.
    /// forgetFailed: 끝내 실패한 읽기·쓰기가 있던 세션이면 UID 를 잊어, 뗐다 다시 댄 같은 태그를 새 접촉으로 잡는다(main 운영 루프 · 2.2.42).
    void EndSession(bool forgetFailed = false);
    /// 이 세션에 끝내 실패한 읽기·쓰기가 있었나 — EndSession 이 내리므로 그 앞에서 본다.
    bool SessionFailed() const { return mSessionFailed; }

    /// AccessKey 변경 (KEY_B). 기본은 1.0과 동일 값.
    void SetAccessKey(const uint8_t key[6]);

    /// 디버그용: 마지막 MFRC522 상태 코드.
    MFRC522::StatusCode LastStatus() const { return mLastStatus; }

    /// 진단용 레지스터 읽기 (examples/RegisterProbe·IntegrityTest 전용 — 운영 경로 미사용).
    uint8_t ReadReg(MFRC522::PCD_Register reg) { return mMfrc522.PCD_ReadRegister(reg); }
    /// 리더 모듈 상태를 PC 에 알린다 — **판정에 쓴 그 값**을 받는다(여기서 다시 읽지 않는다). 살아 있으면 `Firmware Version: 0x92 = v2.0`
    /// 꼴, 죽었으면(0x00·0xFF) 값과 무관하게 `Firmware Version: 0x0 = (unknown)` + `WARNING: Communication failure…`.
    /// 올눈·델파이 TraceQ 는 ` 0x0 = (unknown)` 과 정확히 같을 때만 "리더기 연결 콘넥터 확인" 음성을 낸다(0xFF 로는 못 냈다 · 18차).
    /// 와이어 글자는 제품의 계약이다(세척관리 `module_state_of` · SeePro · 올눈 · t_ii20).
    void ReportVersionToSerial(uint8_t version);

private:
    bool ensureAuthenticated(uint8_t block);   // 섹터 캐시 활용 인증
    bool authenticate(uint8_t block);          // 위 + 실패하면 같은 태그를 다시 골라 한 번 더
    bool reselect();                           // 카드 쪽 오류 뒤 같은 태그를 다시 고른다(없거나 다른 태그면 거짓 · mLost)
    bool wakeSame();                           // 이 세션의 UID 를 WUPA 로 깨워 선택(다른 태그는 대기로 돌리고 거짓)
    void park();                               // 끝내 실패한 순간 — 태그를 다시 선택해 둔다(들고 있으면 EndSession 이 재움 · 다시 대면 새 접촉)
    RfidResult writeRetries(uint8_t block, const uint8_t buffer[16]);
    RfidResult readOnce(uint8_t block, uint8_t buf[MIFARE_READ_BUFFER_SIZE]);

    /**
     * 인증 캐시만 무효화 (StopCrypto1 하지 않음) — **세션 내부** 복구용.
     *
     * MIFARE 카드는 인증 후 암호화 상태를 유지하므로, 세션 도중 리더만
     * StopCrypto1 로 평문화하면 이후 모든 인증이 실패한다(실기 확인).
     * 섹터 전환·읽기/쓰기 실패 재시도는 반드시 이것을 쓴다.
     */
    void dropAuthCache();

    /**
     * 리더의 암호화 상태 해제 — **세션 경계** 전용.
     * (EndSession 의 HaltA 뒤, 태그 이탈/교체 감지, 인증 실패, 초기화)
     * 리더가 암호화 상태로 굳으면 이후 REQA 가 전부 실패하므로 무조건 호출한다.
     */
    void stopCrypto();

    void pcdSoftReset();
    RfidResult writeOnce(uint8_t block, const uint8_t buffer[16]);
    RfidResult writeVerified(uint8_t block, const uint8_t buffer[16]);   // 재시도·검증 정본(Write·WriteBlocks 공용)
    bool verifyBlock(uint8_t block, const uint8_t expected[16]);

    MFRC522 mMfrc522;
    MFRC522::MIFARE_Key mAccessKey{};   // KEY_B
    MFRC522::MIFARE_Key mDefaultKey{};  // FFx6 — 새 태그 초기화용

    // 인증 캐시: 같은 섹터 + 같은 태그(UID) 이면 재인증 skip
    bool    mAuthValid{false};
    uint8_t mAuthSector{0xFF};
    uint8_t mAuthUid[10]{};
    uint8_t mAuthUidSize{0};
    // 마지막으로 Connected 를 돌려준 태그의 UID — "같은 태그는 한 접촉에 1회만" 은 이것으로 판정한다(EndSession 이 안 지운다).
    // ★[사장님 확인 09-27] 현장에서 태그를 **올려 두지 않는다** — 접촉하고 바로 뗀다(1초 미만). 그래도 그 0.x초
    //  동안 루프가 수십 번 돌아 같은 태그가 계속 보이므로 이 판정이 없으면 한 번 댄 것이 수십 번 처리된다.
    uint8_t mLastUid[10]{};
    uint8_t mLastUidSize{0};
    // 다시 고르기에 실패한 세션 — 태그가 떠났다. 남은 읽기·쓰기는 곧바로 실패(세션이 시작될 때 = Poll 의 Connected 가 내린다).
    bool    mLost{false};
    // 이 세션에 끝내 실패한 읽기·쓰기가 있었다 — EndSession(true) 가 UID 를 잊는다(EndSession 이 내린다).
    bool    mSessionFailed{false};

    // 리더가 실제로 암호화(Crypto1) 상태인지 — 캐시 유효성과 별개로 추적한다.
    // 캐시를 버려도(dropAuthCache) 리더는 암호화 상태로 남아 있어야 nested
    // authentication 이 성립하고, 세션을 끝낼 때는 반드시 해제해야 한다.
    bool    mCryptoOn{false};

    // 태그 상태 추적
    bool mTagPresentPrev{false};
    bool mTagPresent{false};
    uint8_t mMissCount{0};   // 접촉 중 카드의 연속 무응답 횟수(Poll 디바운스 — 잡음 한 표본에 "뗐다" 로 보지 않는다)

    bool mInitialized{false};
    MFRC522::StatusCode mLastStatus{MFRC522::STATUS_OK};
};
