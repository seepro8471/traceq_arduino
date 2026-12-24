#pragma once

#include <ArduinoJson.h>

#include "BaseProcessor.hpp"
#include "TraceQ_Arduino/data/Company.hpp"
#include "TraceQ_Arduino/data/System.hpp"
#include "TraceQ_Arduino/data/nvm/AlarmOption.hpp"
#include "TraceQ_Arduino/data/nvm/DeviceOption.hpp"
#include "TraceQ_Arduino/data/nvm/DisinfectionOption.hpp"
#include "TraceQ_Arduino/data/nvm/ManagerOption.hpp"
#include "TraceQ_Arduino/data/nvm/RecordOption.hpp"
#include "TraceQ_Arduino/module/rtc/DefaultRtc.hpp"
#include "TraceQ_Arduino/ui/LcdPrinter.hpp"

/**
 * SerialProcessor 2.1 — 1.0(=1.4.1) 대비 변경점:
 *
 *  - 수신은 1.0과 동일하게 raw(프레이밍 없음) + STX·JSON 혼용을 수용한다.
 *    현장 PC(SeePro/TraceQ_Python/구 TraceQ Desktop)는 `Z`/`G1..G5`/`C·M·S`를
 *    STX 없이 raw cp949로 보내므로, STX 프레임만 받는 방식(2.0 초기 ReadFrame)은
 *    현장과 정면 충돌해 폐기했다. serialEvent가 `Serial.readBytes(buf, 511)`로
 *    읽되 마지막 1바이트를 남겨 NUL 종료를 보장한다(1.0의 512B 만재 시 NUL
 *    미보장 OOB를 수정).
 *
 *  - legacy 프로토콜(1.0 SerialProcessor_legacy.cpp) 전 분기 이식:
 *    'Z' 인증, C/M/S 태그 발급, legacy_loop_process(PSOk/Z 핸드셰이크 +
 *    B; C; S; G; W; 섹터 덤프 + "Ok!").
 *
 *  - 모든 substring/검색이 dst 크기 명시(`str_substring_safe`)로만 호출.
 *
 *  - JSON 파싱은 serialEvent 의 수신 버퍼(`kFrameBufferSize` = 512 byte) 안에서만 동작 — 1.0의 `char json[512]`
 *    + `str_substring_c_range` 콤보 대신 ArduinoJson에 frame buffer를 직접 넘김.
 *
 *  - cfg_new_tag type_id 0/2의 키 전환(공장↔TraceQ)을 RfidController의
 *    InstallTraceQKeys/RestoreFactoryKeys로 완전 지원 (2.0에서 미구현이던 것).
 */
class SerialProcessor : public BaseProcessor
{
public:
    static constexpr size_t kFrameBufferSize{512};

    enum class ProcessKind : uint8_t
    {
        NotJson = 0,
        DeserializeError,
        NewTag,
        GetConfig,
        SetConfig,
        SetDateTime,
        Unknown,
    };

    SerialProcessor(Tag &tag, TagSerial &tagSerial, Process &process, RfidController &scanner)
        : BaseProcessor(tag, tagSerial, process, scanner) {}

    bool IsAuthenticated() const { return mIsAuthenticated; }

    /// 스코프 태그 접촉 시 검사자료 업로드 (레거시 단일 경로 — 2.2.0 에서
    /// Latest 갈래 삭제, 사용자 확정).
    void LoopProcess(LcdPrinter &printer);

    /// [사장님 12-24] `Ok!` 뒤 완료 표시를 못 쓴 스코프를 PC 에 **한 번** 알린다: `Not Complete Write 0012`(세척관리가 "다시 대 주세요").
    /// main 이 loop 머리마다 부른다. quiet = 접촉 뒤 700ms 조용함 — `Ok!` 와 한 덩이로 붙으면 델파이가 그 기록을 저장하지 않는다.
    void ReportMissedComplete(bool quiet);

    /// 길이 검증된 buffer로부터 ProcessKind 판별.
    ProcessKind GetProcessKind(const char *buffer, size_t length, LcdPrinter &printer);

    void NewTag(DefaultRtc &rtc, LcdPrinter &printer);

    void WriteOptionData(AlarmOption &, DeviceOption &, DisinfectionOption &,
                         ManagerOption &, RecordOption &, DefaultRtc &, LcdPrinter &);

    void UpdateOptionData(AlarmOption &, DeviceOption &, DisinfectionOption &,
                          ManagerOption &, RecordOption &, DefaultRtc &, LcdPrinter &);

    void UpdateDateTime(DefaultRtc &rtc, LcdPrinter &printer);

    /// 1.0의 legacy 프로토콜 진입점 (SERVER 타입 전용).
    /// 미인증 상태에선 'Z' 포함 여부로 인증, 인증 후엔 C/M/S 태그 발급.
    void LegacySerialEvent(const char *buffer, size_t length, LcdPrinter &printer);

    /// 레거시 시각 동기 `T{년};{월};{일};{요일};{시};{분};{초};` (사장님 판정 09-27 — PC 시각을 그대로 받는다).
    /// 요일 칸은 세척관리 0=일 · 델파이 TraceQ 1=일 로 서로 달라 쓰지 않는다(날짜에서 유도된다).
    /// 범위를 벗어나면 저장하지 않고 알린다(메뉴 입력과 같은 규칙 · 2.2.1).
    void LegacySetDateTime(const char *buffer, DefaultRtc &rtc, LcdPrinter &printer);

protected:
    /// 1.0의 legacy 검사자료 업로드 — W/D 완료 검증 → PSOk/Z 핸드셰이크 →
    /// 섹터 5,6[,7,8],14 + B; C; S; G; W; 블록 덤프 + "Ok!".
    bool legacy_loop_process(LcdPrinter &printer);
    bool clear_gateway_and_subject();
    bool commit_dump_done();
    bool clear_patient();

    /// 1.0의 C/M/S 태그 발급 (4초 대기, 1초 간격 비프).
    void legacy_create_tag(const char *buffer, LcdPrinter &printer);

    bool update_device_option(DeviceOption &deviceOption, DefaultRtc &rtc);
    void update_alarm_option(AlarmOption &alarmOption);
    void update_disinfection_option(DisinfectionOption &disinfectionOption);
    void update_record_option(RecordOption &recordOption);

private:
    /// PSOk 송신 후 550ms(10ms×55) 안에 'Z' 1바이트 수신 대기 — 시간만 1.0 과 같다. 들여다보기(peek)라
    /// 'Z' 가 아닌 바이트가 앞이면 소비하지 않고 곧장 실패한다.
    static bool legacy_is_connected();

    /// 섹터의 데이터 블록들을 legacy_print_block으로 연속 출력.
    void legacy_print_sector(uint8_t sector);

    /// 블록 1개를 "TTBB{32자 hex};" 37자+CRLF로 출력 (읽기 실패 시 0 덤프 — 1.0과 동일).
    void legacy_print_block(uint8_t sectorTrailer, uint8_t block, bool zeroOnly = false);

    /// buffer[0](C/M/S)에 따라 태그 타입 파싱. 실패 시 -1.
    int legacy_parse_tag(const char *buffer);
    int legacy_parse_manager_tag(const char *buffer);
    int legacy_parse_scope_tag(const char *buffer);

private:
    bool mIsAuthenticated{false};
    unsigned char mLegacyBuffer[MIFARE_BLOCK_SIZE]{};
    /// legacy 덤프 중 블록 읽기 실패 횟수 — 0 이 아니면 전송 데이터가 일부
    /// 0 으로 나갔다는 뜻이라 담당자에게 알려야 한다 (와이어 포맷은 불변).
    uint8_t mLegacyReadFailures{0};
    /// 완료 표시를 못 쓴 스코프 한 칸(없으면 -1) — 다시 대서 완료되면 내리고, 60초가 지나면 잊는다.
    static constexpr uint32_t kMissKeepMs{60000UL};
    int16_t  mMissScope{-1};
    uint32_t mMissMs{0};
    bool     mMissSent{false};
    StaticJsonDocument<kFrameBufferSize> mDocument;
};
